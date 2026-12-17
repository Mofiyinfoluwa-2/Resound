#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include "driver/i2s_std.h"
#include "driver/gpio.h"
#include "secrets.h"

#define WORKER_URL    "https://zero-waste-speaker-stt.mofinak.workers.dev"

#define DAC_BCLK_PIN   GPIO_NUM_4
#define DAC_WS_PIN     GPIO_NUM_5
#define DAC_DOUT_PIN   GPIO_NUM_18

#define SAMPLE_RATE     16000
#define TTS_VOLUME      0.4f
#define TONE_VOLUME     0.15f

static i2s_chan_handle_t tx_chan;

#define MAX_AUDIO_SIZE 200000
static uint8_t *uploadBuffer = nullptr;
static size_t uploadOffset = 0;
static bool uploadError = false;

WebServer server(80);

void addCorsHeaders() {
    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.sendHeader("Access-Control-Allow-Methods", "POST, OPTIONS");
    server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
}

void setupI2sTx() {
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &tx_chan, NULL));

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = DAC_BCLK_PIN,
            .ws   = DAC_WS_PIN,
            .dout = DAC_DOUT_PIN,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx_chan, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(tx_chan));
}

String urlEncode(String str) {
    String encoded = "";
    char hex[4];
    for (size_t i = 0; i < str.length(); i++) {
        char c = str.charAt(i);
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            encoded += c;
        } else {
            sprintf(hex, "%%%02X", c);
            encoded += hex;
        }
    }
    return encoded;
}

void playProcessingTone() {
    const int tone1_freq = 600;
    const int tone2_freq = 800;
    const int tone_duration_ms = 120;
    const int pause_ms = 60;

    int16_t sample_buffer[256];

    auto playTone = [&](int freq, int duration_ms) {
        int total_samples = (SAMPLE_RATE * duration_ms) / 1000;
        for (int i = 0; i < total_samples; i += 128) {
            int chunk = min(128, total_samples - i);
            for (int j = 0; j < chunk; j++) {
                float t = (float)(i + j) / SAMPLE_RATE;
                int16_t sample = (int16_t)(sinf(2.0f * PI * freq * t) * 32767.0f * TONE_VOLUME);
                sample_buffer[j * 2] = sample;
                sample_buffer[j * 2 + 1] = sample;
            }
            size_t bytes_written = 0;
            i2s_channel_write(tx_chan, sample_buffer, chunk * 2 * sizeof(int16_t), &bytes_written, 1000);
        }
    };

    playTone(tone1_freq, tone_duration_ms);
    delay(pause_ms);
    playTone(tone2_freq, tone_duration_ms);
}

void playTTS(String text) {
    String encoded = urlEncode(text);
    String url = "http://api.voicerss.org/?key=" + String(VOICERSS_API_KEY) + "&hl=en-us&c=WAV&f=16khz_16bit_mono&src=" + encoded;
    Serial.println("Fetching WAV: " + url);

    HTTPClient http;
    http.begin(url);
    int code = http.GET();
    if (code != 200) {
        Serial.printf("HTTP error: %d\n", code);
        http.end();
        return;
    }

    int len = http.getSize();
    if (len <= 0) {
        Serial.println("Empty response");
        http.end();
        return;
    }

    uint8_t* wavData = (uint8_t*)malloc(len);
    if (!wavData) {
        Serial.println("Malloc failed");
        http.end();
        return;
    }
    WiFiClient* stream = http.getStreamPtr();
    size_t read = 0;
    while (http.connected() && read < len) {
        int available = stream->available();
        if (available > 0) {
            int chunk = stream->readBytes(wavData + read, available);
            read += chunk;
        }
        yield();
    }
    http.end();
    Serial.printf("Downloaded %d bytes\n", read);

    if (read < 44 || memcmp(wavData, "RIFF", 4) != 0 || memcmp(wavData + 8, "WAVE", 4) != 0) {
        Serial.println("Invalid WAV header");
        free(wavData);
        return;
    }

    uint32_t dataOffset = 12;
    uint32_t dataSize = 0;
    while (dataOffset + 8 <= read) {
        if (memcmp(wavData + dataOffset, "data", 4) == 0) {
            dataSize = *(uint32_t*)(wavData + dataOffset + 4);
            dataOffset += 8;
            break;
        }
        uint32_t chunkSize = *(uint32_t*)(wavData + dataOffset + 4);
        dataOffset += 8 + chunkSize;
    }

    if (dataSize == 0 || dataOffset + dataSize > read) {
        Serial.println("Data chunk not found or invalid");
        free(wavData);
        return;
    }

    uint8_t* pcm = wavData + dataOffset;
    size_t numSamples = dataSize / 2;
    int16_t* outBuf = (int16_t*)malloc(512 * 2 * sizeof(int16_t));
    if (!outBuf) {
        free(wavData);
        return;
    }

    size_t idx = 0;
    while (idx < numSamples) {
        size_t chunkSamples = min((size_t)512, numSamples - idx);
        for (size_t i = 0; i < chunkSamples; i++) {
            int16_t sample = *(int16_t*)(pcm + (idx + i) * 2);
            int16_t scaledSample = (int16_t)(sample * TTS_VOLUME);
            outBuf[i * 2] = scaledSample;
            outBuf[i * 2 + 1] = scaledSample;
        }
        size_t bytesToWrite = chunkSamples * 2 * sizeof(int16_t);
        size_t written = 0;
        i2s_channel_write(tx_chan, outBuf, bytesToWrite, &written, 1000);
        idx += chunkSamples;
    }

    free(outBuf);
    free(wavData);
    Serial.println("Playback done.");
}

String sendToWorker(uint8_t *audioData, size_t audioLength) {
    HTTPClient http;
    http.begin(WORKER_URL);
    http.addHeader("Content-Type", "audio/wav");
    http.setConnectTimeout(10000);
    http.setTimeout(10000);

    Serial.println("Forwarding audio to Worker...");
    int code = http.POST(audioData, audioLength);
    String response = "";
    if (code == 200) {
        response = http.getString();
        Serial.println("LLM response: " + response);
    } else {
        Serial.printf("Worker POST failed, HTTP code: %d\n", code);
    }
    http.end();
    return response;
}

void handleUploadProgress() {
    HTTPUpload& upload = server.upload();

    if (upload.status == UPLOAD_FILE_START) {
        uploadOffset = 0;
        uploadError = false;
        if (uploadBuffer == nullptr) {
            uploadBuffer = (uint8_t *)ps_malloc(MAX_AUDIO_SIZE);
            if (uploadBuffer == nullptr) {
                Serial.println("ERROR: PSRAM allocation failed in upload start");
                uploadError = true;
                return;
            }
        }
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (uploadError) return;
        size_t chunkSize = upload.currentSize;
        if (uploadBuffer && (uploadOffset + chunkSize <= MAX_AUDIO_SIZE)) {
            memcpy(uploadBuffer + uploadOffset, upload.buf, chunkSize);
            uploadOffset += chunkSize;
        } else {
            uploadError = true;
            Serial.println("ERROR: Upload buffer overflow");
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        Serial.printf("Upload complete: %u bytes\n", uploadOffset);
    }
}

void handleUploadComplete() {
    addCorsHeaders();

    if (uploadError || uploadBuffer == nullptr || uploadOffset == 0) {
        server.send(400, "text/plain", "Audio upload failed");
        return;
    }

    playProcessingTone();

    String llmText = sendToWorker(uploadBuffer, uploadOffset);

    if (llmText.length() > 0) {
        server.send(200, "text/plain", llmText);
    } else {
        server.send(500, "text/plain", "LLM error or no response");
    }

    if (llmText.length() > 0) {
        playTTS(llmText);
    }
}

void handleOptions() {
    addCorsHeaders();
    server.send(204);
}

void setup() {
    Serial.begin(115200);
    delay(1000);

    uploadBuffer = (uint8_t *)ps_malloc(MAX_AUDIO_SIZE);
    if (uploadBuffer == nullptr) {
        Serial.println("FATAL: PSRAM allocation failed at startup.");
        while (1) { delay(1000); }
    }

    setupI2sTx();

    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    Serial.print("Connecting to WiFi");
    while (WiFi.status() != WL_CONNECTED) {
        delay(500);
        Serial.print(".");
    }
    Serial.println("\nConnected!");
    Serial.print("IP address: ");
    Serial.println(WiFi.localIP());

    server.on("/upload", HTTP_POST, handleUploadComplete, handleUploadProgress);
    server.on("/upload", HTTP_OPTIONS, handleOptions);

    server.begin();
    Serial.println("Web server started.");
    Serial.println("Open browser on phone/laptop and POST to:");
    Serial.print("http://");
    Serial.print(WiFi.localIP());
    Serial.println("/upload");
}

void loop() {
    server.handleClient();
}
