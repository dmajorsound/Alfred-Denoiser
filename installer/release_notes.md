<p align="center">
<picture>
<source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/dmajorsound/olAAF/main/installer/mac_ui/logo-dark.png">
<img src="https://raw.githubusercontent.com/dmajorsound/olAAF/main/installer/mac_ui/logo.png" alt="dmajorsound" width="200">
</picture>
</p>

<h2 align="center">Alfred</h2>
<p align="center"><i>A simple Denoiser at your Service</i></p>

Alfred splits a recording into Signal, Noise and Reverb and lets you rebalance them, for dialogue and sound effects.

### Download
- **Mac** (Apple Silicon and Intel): [Alfred-DMGVER-mac.dmg](https://github.com/dmajorsound/Alfred-Denoiser/releases/download/TAGNAME/Alfred-DMGVER-mac.dmg) (VST3, AU, CLAP; installer, uninstaller and a helper for the macOS block)
- **Windows** (64-bit): [Alfred_FILEVER_installer_win64.exe](https://github.com/dmajorsound/Alfred-Denoiser/releases/download/TAGNAME/Alfred_FILEVER_installer_win64.exe) (VST3, CLAP), uninstaller `Alfred_FILEVER_uninstaller_win64.exe`

### Install on Mac
Quit your DAW first, then open the .dmg:
1. Double-click **Install Alfred** and click through.
2. macOS says it can’t be opened? Click **Done**, then double-click **Blocked? Open Privacy & Security**, scroll down and click **Open Anyway**.
3. Double-click **Install Alfred** again and choose **Open**.

The installer is not signed by Apple, so macOS blocks it the first time. Start your DAW; if Alfred does not show up in REAPER: **Options → Preferences → Plug-ins → VST** (or CLAP) **→ Re-scan**.

### Install on Windows
Quit your DAW, open the installer and click through. It puts Alfred into the common plug-in folders.

> [!CAUTION]
> **Windows: "Windows protected your PC" (SmartScreen)**
>
> The installer is not signed by Microsoft.
> 1. Click **More info**.
> 2. Click **Run anyway**.
>
> If your browser blocks the download, choose **Keep** in the download list.

### New in 0.55
- **One engine for voices:** Voice mode now always runs the neural engine (DeepFilterNet3, real time). It takes the noise down evenly, also under the voice, without the pumping and the "musical" noise of the classic engine. The **Neural** button is gone, there is nothing to switch. SFX mode keeps the classic engine, which leaves any sound that is not steady noise alone.
- **Real time only:** **Restore** and **Sidon** are removed, and with them the **Enhance** model button, the 5-second delay, the "play it twice" preview and the Restore license page in the installers. The **Enhance** fader on the Expert tab works as before, in real time. The installers get much smaller (no ONNX Runtime, no models to download) and remove the files older versions installed.
- **Your projects** open as before. Projects made with the classic engine in Voice mode now sound cleaner (neural), with 40 ms more delay that your DAW compensates; projects that used Restore or Sidon keep their Enhance amount with the real-time Enhance.
- If the neural engine's files are ever missing, a red note at the bottom says so and the classic engine runs meanwhile.

### Uninstall
- **Mac:** quit your DAW, open **Uninstall Alfred** in the .dmg (or `Alfred-DMGVER-mac-uninstall.pkg`) and click through (same Open Anyway as above if macOS complains).
- **Windows:** quit your DAW, open `Alfred_FILEVER_uninstaller_win64.exe` and click through (same More info → Run anyway as above if SmartScreen complains). Or **Settings → Apps → Installed apps → Alfred → Uninstall**.

### Help and manual
The **?** button at the top opens a short help; **Read manual** there opens the manual on [dmajorsound.com](https://dmajorsound.com/software/alfred/manual.html).

### Updates
Alfred looks at this page when you open its window. If a newer version is here, a light red dot blinks at the bottom right, left of dmajorsound.com, with the new version ("0.52 is out"). A click downloads the installer for your system into your Downloads folder and opens it (quit your DAW before you click Install). Right-click: download only, choose the download folder, or open this page. Nothing is installed without your click, and no data other than the requests to GitHub is sent.

V VERSION, developed with AI assistance · [dmajorsound.com](https://dmajorsound.com)
