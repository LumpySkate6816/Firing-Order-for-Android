# Firing Order for Android

An Android port of [**Meenic/firing-order**](https://github.com/Meenic/firing-order) — the zero-sample, real-time C++ internal combustion engine & exhaust sound simulator — built with **Jetpack Compose** and **Android AAudio** (`arm64-v8a`).

Every engine sound is synthesized live from cylinder thermodynamics, valve timing, and exhaust pressure waves at **96,000 Hz** (no pre-recorded audio files).

---

## Screenshots

<p align="center">
  <table>
    <tr>
      <th align="center">Portrait Cockpit</th>
      <th align="center">Car &amp; Audio Setup</th>
    </tr>
    <tr>
      <td align="center">
        <img src="media/screenshot-portrait.png" alt="Portrait Cockpit" height="440" />
      </td>
      <td align="center">
        <img src="media/screenshot-setup.png" alt="Car and Audio Setup" height="440" />
      </td>
    </tr>
  </table>
</p>

<p align="center">
  <strong>Landscape Driving</strong><br /><br />
  <img src="media/screenshot-landscape.png" alt="Landscape Driving" width="680" />
</p>

---

## Features

- **20+ Simulated Engines:** Muscle V8, Flat-plane V8, Exotic V10, Grand Prix V10 (18,500 RPM), Rotaries, Turbo Straight-six, Rally 5-cylinder, Boxer Four, Motorcycles, Semi-truck Diesel, Radial & Fighter-plane V12s, and more.
- **Multi-Touch Pedals:** Press and hold **Clutch**, **Brake**, and **Gas** independently with multiple fingers (including **Brake + Gas** together for Launch Control).
- **Full Gearbox & Ignition Controls:** Shift manually (`Gear −`, `N`, `Gear +`), switch to **Automatic Gearbox**, toggle **Ignition**, trigger a **Cold Start**, **Blip** the throttle, or lock steady revs with the **Hold** slider.
- **Auto-Drive Demo Mode:** Let the built-in AI driver warm up, rev, launch, and shift through the gears automatically.
- **Studio Microphones:** Switch live between **Outside**, **Engine bay**, and **Cabin** mic perspectives.
- **Portrait & Landscape Support:** Automatically adapts between vertical and wide two-thumb cockpit layouts without interrupting the engine.

---

## How to Install (No Coding Required)

1. Open the [**Releases**](../../releases) page on the right side of this GitHub repository.
2. Download **`firing-order-android.apk`** onto your Android phone *(requires Android 8.0+ on 64-bit ARM / `arm64-v8a`)*.
3. Tap the downloaded `.apk` file to install it. If prompted, enable **Allow from this source** for your browser or file manager.
4. Open **Firing Order**, pick an engine from the top dropdown, tap **▶ Start**, and drive using the pedals and shifter.

> **Tip:** Headphones or external speakers make a huge difference for deep V8 burbles and turbo flutter.

---

## How to Build from Source

1. Clone this repository:
   ```bash
   git clone https://github.com/YOUR_USERNAME/firing-order-android.git
   ```
2. Open the project folder in **Android Studio**.
3. In **SDK Manager → SDK Tools**, make sure **NDK (Side by side)** and **CMake** are installed.
4. Click **Run ▶** to install on a connected phone, or **Build → Build Bundle(s) / APK(s) → Build APK(s)** to export an `.apk`.

---

## Credits & License

- Original C++ engine simulator and physics engine by **Meenic**: https://github.com/Meenic/firing-order
- Licensed under the **MIT License** — see [`LICENSE`](./LICENSE) for full details.