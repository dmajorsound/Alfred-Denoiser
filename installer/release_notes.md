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

### New in 0.54
- **Presets:** the **Preset** button above the spectrum opens a list of starting points for typical recordings (light cleanup, exterior and traffic, hum and air conditioning, drying the room, voice-over and ADR, field recordings, room tone). A preset sets the faders, thresholds, Enhance, Mode and Preserve Transients; your noise print, the view and the engine switches stay. The same list is in your DAW's preset menu.
- **Every sample rate:** the **Neural** engine and **Restore / Sidon** now work at 44.1, 88.2, 96, 192 kHz and more, not only at 48 kHz. Alfred converts only for the networks (a few ms more delay outside 48 kHz); the rest of the sound stays at your session's rate. At 48 kHz nothing changes.

### Enhance: Restore and Sidon (since 0.37)
The **ENHANCE** button next to NEURAL chooses how the Enhance fader works: Classic, **Restore** or **Sidon**. The two new ones are networks that bring a voice closer to a studio recording. They need several seconds of audio at once and are **not real time**:
- **Listening (since 0.39):** play a passage once. You hear it without the network while Alfred prepares it in the background (a red line at the bottom tells you). Play the same passage again and you hear the restored voice. Looping a passage works too.
- **Rendering** (in REAPER: right-click the item, *Apply track/take FX to items as new take*, or Render) always includes it.

With one of them chosen, Alfred's delay is 5 seconds longer; REAPER compensates for it. Voice mode, any sample rate (since 0.54).
- **Restore** keeps the timing and character of the voice; the Enhance fader blends it in.
- **Sidon** builds the voice anew. It is slow (about real time) and is either on or off.

> [!NOTE]
> Restore is under the OpenRAIL license. Whoever uses it, or audio made with it, agrees to its use restrictions: no unlawful, harmful, harassing or discriminating use. Both installers show the license and ask you to accept it before Restore is installed (since 0.38); the text is also installed next to the model (`restore-LICENSE-OpenRAIL.txt`). Sidon is under the MIT License.

### Uninstall
- **Mac:** quit your DAW, open **Uninstall Alfred** in the .dmg (or `Alfred-DMGVER-mac-uninstall.pkg`) and click through (same Open Anyway as above if macOS complains).
- **Windows:** quit your DAW, open `Alfred_FILEVER_uninstaller_win64.exe` and click through (same More info → Run anyway as above if SmartScreen complains). Or **Settings → Apps → Installed apps → Alfred → Uninstall**.

### Help and manual
The **?** button at the top opens a short help; **Read manual** there opens the manual on [dmajorsound.com](https://dmajorsound.com/software/alfred/manual.html).

### Updates
Alfred looks at this page when you open its window. If a newer version is here, a light red dot blinks at the bottom right, left of dmajorsound.com, with the new version ("0.52 is out"). A click downloads the installer for your system into your Downloads folder and opens it (quit your DAW before you click Install). Right-click: download only, choose the download folder, or open this page. Nothing is installed without your click, and no data other than the requests to GitHub is sent.

V VERSION, developed with AI assistance · [dmajorsound.com](https://dmajorsound.com)
