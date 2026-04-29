# Audio Lab - ESP32 Bluetooth Speaker
 
Stream audio from Spotify (or any Bluetooth source) to a PCM5102 DAC using an ESP32. 

Built with ESP-IDF v6.0.
 
---
 
## Hardware
 
| Component | Details | My components |
|-----------|---------|----------|
| MCU | ESP32 (original — S2/C3/C6/H2 do not support Classic Bluetooth) | ESP32 |
| DAC | PCM5102 I2S module | PCM5102A DAC Decoder GY-PCM5102 (purple board) |
| Amp | Any external amplifier board | TPA3116D2 XH-M543 12V 24V 120W*2 Dual Channel Digital Power Audio Amplifier |
| Speaker | Any speakers suitable for your amplifier | Bose Acoustimass 5 |
 
### Wiring
 
| ESP32 GPIO | PCM5102 Pin |
|-----------|------------|
| GPIO 26 | BCK (bit clock) |
| GPIO 25 | LCK (LRCK / word select) |
| GPIO 27 | DIN (data in) |
| GPIO 32 | XSMT (unmute) |
| GND | GND |
 
PCM5102 control pins: `FMT=GND`, `FLT=GND`, `DEMP=GND`, `SCK=GND`, `VIN=5V`
 
> ⚠️ BCK and DIN are easy to swap — double check against your module's silkscreen.
 
My [PCM5102 wiring](img/audio-lab-pcm5102-esp32.jpg)

---
 
## Features
 
- Bluetooth Classic A2DP Sink — phone sees ESP32 as a speaker
- AVRCP target — prevents phone from cutting the stream
- Ring buffer + dedicated I2S task (core 1) — decoupled from BT stack
- XSMT GPIO mute on start/stop — eliminates power-on/off thud
<!-- - 5-band software biquad EQ — no extra hardware needed -->
---
 
## sdkconfig Requirements
 
```
CONFIG_BT_ENABLED=y
CONFIG_BT_BLUEDROID_ENABLED=y
CONFIG_BT_CLASSIC_ENABLED=y
CONFIG_BT_A2DP_ENABLE=y
CONFIG_BT_AVRCP_ENABLE=y
CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY=y
```
 
---
 
## Build & Flash
 
```bash
idf.py set-target esp32
idf.py menuconfig   # verify BT settings above
idf.py build flash monitor
```
 
---
 
## Usage
 
1. Power on the ESP32
2. On your phone, scan for Bluetooth devices → connect to `ESP32 Speaker`
3. Play audio from Spotify — it routes to the PCM5102 DAC output
---
 
## CMakeLists.txt Dependencies
 
```cmake
REQUIRES bt nvs_flash esp_driver_i2s esp_ringbuf esp_driver_gpio
```