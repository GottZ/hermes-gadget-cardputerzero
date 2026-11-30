# The CardputerZero as this app sees it

Facts the port relies on, measured on a CardputerZero with the stock image
(Debian 13 trixie, kernel 6.18 for the Raspberry Pi Compute Module 0, launcher
APPLaunch 0.6.111) in November 2026. Node numbers can differ between boots and
images; the app finds every device by name.

| Part | Linux interface | Notes |
|---|---|---|
| Display, 1.9" ST7789, 320x170 | DRM `panel-mipi-dbi` with fbdev emulation: `/dev/fb_lcd` (a link to `/dev/fbN`), RGB565 little-endian, stride 640, rotate 0; DRM `/dev/dri/cardputer-zero-internal` | Writing the mmap'd memory is enough; the emulation pushes changed pages to the panel. Group `video` |
| Backlight | `/sys/class/backlight/backlight/brightness`, `max_brightness` 100 | Group `video` may write |
| Keyboard (TCA8418, 46 keys) | evdev `tca8418c`: `/dev/input/cardputer-zero-internal`, `/dev/input/by-path/platform-3f804000.i2c-event` | The driver applies the Fn and Sym layers and reports ordinary key codes (Fn+F/Z/X/C arrows, Fn+1..0 F1..F10, Sym+S `:` as `KEY_KP2`, Sym+N `/` as `KEY_HENKAN`, Sym+B `.` as `KEY_HIRAGANA` ...). No autorepeat. Group `input` may read and write: written events reach every reader |
| Headphone jack | evdev `ES8389-Audio Headphones`, `SW_HEADPHONE_INSERT` | |
| Audio, ES8389 codec | ALSA card `ES8389Audio`, held by PipeWire (pipewire-pulse); default sink and source `*.platform-sound.stereo-fallback`, 48 kHz stereo | `pipewire-alsa` is not installed, so apps use PulseAudio. The capture path is set low (PGA 24 dB, ALC off): speech from the device's own speaker arrives near -62 dBFS, and a capture stream opens with a click near 0 dBFS. WirePlumber's default sink volume for a new route is 40 % (the image sets 60 % for its default) |
| Camera IMX219 | libcamera; `rpicam-vid` / `rpicam-still` from `rpicam-apps-lite` | `--mode 1640:1232:10:P` gives the full field (otherwise 320x240 or 640x480 output picks a 1280x960 centre crop); first frames after about 3.3 s; `rpicam-vid` uses about 63 MB |
| IMU BMI270 + compass BMM150 | IIO devices named `bmi270`, `bmm150` (numbers not stable) | Accelerometer in m/s^2 per LSB (`in_accel_scale`); lying flat, screen up, z reads about +9.8 m/s^2 |
| Battery gauge BQ27220 | `/sys/class/power_supply/bq27220-0/uevent` | capacity, voltage, current, temperature, status |
| Infrared | LIRC: transmitter `gpio-ir-tx`, receiver `gpio_ir_recv` (`/sys/class/rc/rcN/lircM`) | Group `video` may use them |
| RTC RX8130 | `/dev/rtc0` (root only) | The system clock is kept by systemd-timesyncd |
| Wi-Fi | NetworkManager on `wlan0`; signal in `/proc/net/wireless` | The launcher's settings and first-start wizard own Wi-Fi |
| Launcher | APPLaunch, a user service; reads `/usr/share/APPLaunch/applications/*.desktop` | Starts `Exec` as the user, stops drawing while an app runs, ends the app's process group when ESC is held 3 s, and does not take screenshots while an app runs |
