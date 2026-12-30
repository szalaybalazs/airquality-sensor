# Sen66-sensor

Live web page and Home Assistant sensors for a Sensirion SEN66, running on an
ESP32-C6 SuperMini or a NodeMCU (ESP8266).

There are two versions of the firmware, for different boards:

- **ESPHome**, in `esphome/`, for the ESP32-C6 SuperMini: Home Assistant without an MQTT broker, and updates from
  a website. No deep sleep. See [ESPHome version](#esphome-version).
- **Arduino**, in `sen66_webserver/`, for the NodeMCU: custom web page, MQTT and optional deep sleep.
  The wiring, build, Home Assistant and deep sleep sections below are about this one.

## Wiring

| SEN66 pin | NodeMCU |
|---|---|
| 1 VDD | 3V3 (never 5 V) |
| 2 GND | GND |
| 3 SDA | D2 |
| 4 SCL | D1 |
| 5, 6 | leave open |

Uses the internal pull-ups at 20 kHz, for bench testing with a cable under 10 cm.
With external 10 kΩ pull-ups, set `I2C_HZ` to 100000.

## Build and flash

Put your Wi-Fi and MQTT details in `sen66_webserver/credentials.h`. Git ignores that
file, so a fresh clone needs one like this:

```cpp
#pragma once

const char* ssid = "YOUR_WIFI_NAME";
const char* password = "YOUR_WIFI_PASSWORD";

const char* mqtt_host = "";
const int mqtt_port = 1883;
const char* mqtt_user = "";
const char* mqtt_password = "";
```

    brew install platformio
    pio run
    pio run -t upload
    pio device monitor

Open the address shown in the monitor. For an ESP32 DOIT DevKit, use
`pio run -e esp32 -t upload` and wire SDA to GPIO 21 and SCL to GPIO 22.

## Home Assistant

The board publishes over MQTT and announces itself through MQTT discovery, so there
is no YAML to write.

1. In Home Assistant, install and start the **Mosquitto broker** add-on. If you
   already run an MQTT broker, use that one.
2. Add a Home Assistant user for the sensor, for example `sen66`. Mosquitto accepts
   Home Assistant logins.
3. Under Settings > Devices & services, add the **MQTT** integration.
4. In `credentials.h`, set `mqtt_host` to the broker's IP address, and `mqtt_user` and
   `mqtt_password` to that login.
5. Flash the board. The monitor should print `MQTT connected`.

A device called `SEN66-sensor-1` appears under the MQTT integration with PM1, PM2.5,
PM4, PM10, CO2, temperature, humidity, VOC index and NOx index.

Leave `mqtt_host` empty to run only the web page. Give each additional board its own
`HOSTNAME`.

### Settings

These are on the device page in Home Assistant and need no reflashing. The broker
keeps them across restarts.

| Setting | Range | Default |
|---|---|---|
| Update interval | 1 to 3600 s | 10 s |
| Temperature offset | -10 to 10 °C, added to the reading | 0 |
| Altitude | 0 to 3000 m, for CO2 pressure compensation | 0 |
| Deep sleep | on or off | off |

The interval only affects Home Assistant. While the board is awake, the web page
updates every second.

### Deep sleep

**Connect D0 to RST before turning this on.** Without that wire the board goes to
sleep and never wakes up. If that happens, turn the switch off in Home Assistant and
press RST.

- The board sleeps between updates when the interval is 120 s or longer.
- The web page is offline while it sleeps.
- Changed settings are picked up at the next wake-up. Until then, Home Assistant may
  show the old value.
- After a power-on it stays awake for 2 minutes.
- Unplug the D0-RST wire while flashing, because it can block the upload.
- The sensor keeps measuring while the board sleeps, because stopping it would
  disturb the CO2 self-calibration.

### Troubleshooting

| Monitor shows | Meaning |
|---|---|
| `code -2` | Broker not reachable: check the IP address and port |
| `code 4` or `code 5` | Wrong user name or password |

## ESPHome version

The config is `esphome/sen66.yaml`, for an ESP32-C6 SuperMini wired like this:

| SEN66 pin | Wire | Board | Pull-up |
|---|---|---|---|
| 1 VDD | red | 3V3 (never 5 V) | |
| 2 GND | black | GND | |
| 3 SDA | green | 20 | 1 kΩ to 3V3 |
| 4 SCL | yellow | 19 | 1 kΩ to 3V3 |
| 5, 6 | | leave open | |

Flash a new board over USB:

    brew install esphome
    esphome run esphome/sen66.yaml

After that it updates itself, see [Updates](#updates).

### Several boards

Flash the same config to every board. Each one adds the last six characters of its MAC
address to its name, for example `sen66-a1b2c3`, so names never clash. Rename each
device by room in Home Assistant.

### Setting up Wi-Fi

The firmware contains no Wi-Fi details. A new board offers two ways to choose a network,
and so does a board that can't reach its Wi-Fi for about 90 seconds. Both turn off once
it is connected.

- **Hotspot:** join the Wi-Fi network named after the board, for example
  `sen66-a1b2c3`. The setup page should open by itself. If not, go to
  `http://192.168.4.1`. The hotspot has no password, so while it is on, anyone nearby
  can change the board's Wi-Fi or upload firmware to it.
- **Bluetooth:** open <https://www.improv-wifi.com> in Chrome or Edge, or use the Home
  Assistant app. Press the board's BOOT button when asked to authorize.

### Home Assistant and web page

In Home Assistant, the board should show up under Settings > Devices & services as a
discovered ESPHome device. Add it, and Home Assistant gives the board its own encryption
key. Until then, anyone on your network could add it first, so do this soon. If you
used the Arduino version before, delete its old device from the MQTT integration.

- Readings start about a minute after a restart, once the sensor has warmed up.
- Update interval, temperature offset and altitude work as described under
  [Settings](#settings). The board stores them itself, and the interval also applies
  to the web page.
- The web page is at the board's name, for example `http://sen66-a1b2c3.local`. It has no password, and anyone on
  your network can change the settings there.

### Updates

Boards look for a new version at <https://ota.sensors.szalay.me/sen66/manifest.json> at
startup and every 6 hours. Home Assistant then shows an update for each board, and
installs it when you press Install. The web page has an install button too.

To publish a version:

1. Raise `version` in `esphome/sen66.yaml`.
2. Try it on a board over USB with `esphome run esphome/sen66.yaml`. A version that can't
   connect or download can only be replaced over USB or the setup hotspot.
3. Run `AWS_PROFILE=personal ./publish.sh`.

The firmware is public, so never put passwords or keys in `esphome/sen66.yaml`.

The site is a private S3 bucket behind CloudFront, described in `hosting/ota-site.yaml`.
It was created with:

    AWS_PROFILE=personal aws cloudformation deploy --region us-east-1 \
      --stack-name sensor-ota --template-file hosting/ota-site.yaml \
      --parameter-overrides DomainName=ota.sensors.szalay.me \
      BucketName=szalay-sensor-ota HostedZoneId=<zone id of szalay.me>
