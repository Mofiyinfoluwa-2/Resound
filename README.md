# Resound

Resound is an ESP32-based audio response device. It exposes a local HTTP endpoint for WAV audio uploads, forwards the audio to a Cloudflare Worker for processing, returns the generated text response, and plays that response through an I2S DAC using VoiceRSS text-to-speech.

## Features

- Local HTTP server with a `POST /upload` endpoint.
- Accepts uploaded WAV audio (up to 200 KB).
- Forwards audio to the configured Cloudflare Worker.
- Returns the worker's text response to the HTTP client.
- Plays a short processing tone and speaks the response through an I2S DAC.
- Uses PSRAM for the audio upload buffer.

## Hardware

### ReSound v1.0 schematic

![ReSound v1.0 schematic](docs/resound-v1-schematic.webp)

The schematic above illustrates the ESP32-WROVER-B, PCM5102A DAC, PCM1808 ADC, audio input module, and speaker connections for the v1.0 design.

### Demonstration video

[Watch the ReSound demonstration on YouTube](https://youtu.be/Z423uMSqMtE?si=o1tddradfG_2cWn_)

The sketch is configured for an ESP32 board with PSRAM and an I2S DAC such as the PCM5102A.

| I2S signal | ESP32 GPIO |
| --- | ---: |
| BCLK | 4 |
| WS / LRCK | 5 |
| DOUT | 18 |

The I2S output is configured for 16 kHz, 16-bit stereo.

## Software requirements

- Arduino IDE or Arduino CLI with an ESP32 Arduino core that provides the `driver/i2s_std.h` API (ESP-IDF 5-based ESP32 core).
- ESP32 board configuration with PSRAM enabled.
- Built-in ESP32 libraries: `WiFi`, `WebServer`, and `HTTPClient`.

## Configuration

Credentials are intentionally excluded from the repository.

1. Copy `secrets.example.h` to a new file named `secrets.h`.
2. Set your Wi-Fi SSID, Wi-Fi password, and VoiceRSS API key in `secrets.h`.
3. Keep `secrets.h` local; it is ignored by Git.

Example:

```cpp
#define WIFI_SSID "YOUR_WIFI_SSID"
#define WIFI_PASSWORD "YOUR_WIFI_PASSWORD"
#define VOICERSS_API_KEY "YOUR_VOICERSS_API_KEY"
```

The Cloudflare Worker endpoint is configured in `stepa_2.ino` as `WORKER_URL`. Update it if you deploy your own worker.

## Uploading audio

After flashing the sketch, open the Serial Monitor at **115200 baud**. Once connected to Wi-Fi, the ESP32 prints its local IP address.

Send a WAV file to:

```
POST http://<ESP32_IP_ADDRESS>/upload
Content-Type: multipart/form-data
```

The server responds with the text returned by the Cloudflare Worker. The ESP32 then requests speech audio from VoiceRSS and plays it over the I2S output.

## Repository files

- `stepa_2.ino` — main ESP32 sketch.
- `secrets.example.h` — safe configuration template.
- `.gitignore` — excludes local credentials and build/editor artifacts.
- `LICENSE` — GNU General Public License v3.0.

## Security notes

- Never commit `secrets.h`, API keys, or Wi-Fi passwords.
- If credentials have already been shared publicly, rotate them with the relevant provider.
- The local upload endpoint currently has no authentication. Use it only on a trusted network, or add authentication before exposing it beyond your LAN.
- The VoiceRSS request currently uses HTTP. Consider switching to HTTPS if supported by your device/client setup.

## License

This project is licensed under the GNU General Public License v3.0. See [LICENSE](LICENSE).
