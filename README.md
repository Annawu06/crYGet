# crYGet

crYGet is a desktop application for downloading YouTube videos. It is written in C++20 and provides a graphical interface for Windows and Linux. The application runs without Python, yt-dlp, or a browser extension.

[Download stable packages](#stable-packages) · [Test packages](#test-packages)

![crYGet download queue on Linux](screenshots/linux-download-queue.png)

crYGet is part of the [libcr](https://github.com/libcr) project family.

## Get crYGet

### Stable packages

| System | Package | Checksums |
| --- | --- | --- |
| Windows x64 | [2026.10.08 installer](https://github.com/Annawu06/crYGet/releases/download/v2026.10.08/crYGet-Setup-2026.10.08-windows-x64.exe) | This legacy release has no SHA256SUMS asset |
| Debian Forky/Sid x86-64 | [2026.10.10 package](https://github.com/Annawu06/crYGet/releases/download/v2026.10.10/cryget_2026.10.10%2Bdebian.forky_amd64.deb) | [SHA256SUMS](https://github.com/Annawu06/crYGet/releases/download/v2026.10.10/SHA256SUMS) |

### Test packages

| System | Package | Checksums |
| --- | --- | --- |
| Windows 10/11 x64 | [2026.10.11.3 test installer and portable ZIP](https://github.com/Annawu06/crYGet/releases/tag/v2026.10.11.3-windows) | [SHA256SUMS](https://github.com/Annawu06/crYGet/releases/download/v2026.10.11.3-windows/SHA256SUMS) |

Assets named `test` are experimental, regardless of the historical GitHub release badge. For normal use, choose the stable packages above. New CI builds are Actions artifacts, not stable releases. New releases include checksums and build dependency manifests.

On Windows, run the installer and launch crYGet from the Start menu. On Debian Forky, install the matching `.deb` with APT so its dependencies are installed too:

```sh
sudo apt update
sudo apt install ./cryget_2026.10.10+debian.forky_amd64.deb
```

Then launch crYGet from the application menu. This Forky package does not install on Debian 13 Trixie: Trixie provides `libnode115`, while the package requires `libnode137`. If a `dpkg -i` attempt left crYGet unconfigured, remove that package with `sudo apt remove cryget` before installing a build made for your Debian release. Do not mix Forky repositories into Trixie solely to satisfy this dependency.

There is currently no Ubuntu package for 2026.10.10. The older Ubuntu 22.04
package used the previous implementation. This version embeds V8 through
Node 24, while Ubuntu 22.04 provides Node 12. The Debian package requires
`libnode137` and should not be installed on Ubuntu.

Videos with separate MP4 audio and video streams are combined inside crYGet. No FFmpeg executable or library is required. Public YouTube playlist links expand into individual downloads.

## Features

### Downloads

- Add up to 100 YouTube video or public playlist links at a time; playlist entries are expanded in the background with thumbnails so the window stays responsive, and downloads beyond the two active slots are queued. The browse response parser includes a generic video ID fallback. YouTube player requests try Android, embedded, and web clients with matching headers when the watch page has no usable MP4 streams.
- Choose the best available quality, 1080p, or 720p, and select a save folder.
- View download progress, speed, and estimated remaining time.
- Drag videos to change download priority on Linux and Windows. The first two unfinished videos get the active slots; displaced downloads return to the queue and restart from the beginning later. Windows also provides up/down buttons.
- Retry failed downloads and open the output folder from a download card.

### Desktop experience

- Use a native Windows or Linux desktop interface.
- Switch between English, Simplified Chinese, Traditional Chinese, French, Russian, Spanish, and Portuguese interface variants.
- Open the diagnostic log directory from the application when investigating an error.

### Playback URL handling

- Read video information and MP4 stream URLs from YouTube responses.
- Use the embedded V8 engine to handle supported player signature and `n` parameter transformations.
- Download media without running Python, yt-dlp, or ejs.

## Use crYGet

1. Paste one or more YouTube video URLs or public playlist URLs into the link field.
2. Choose a quality setting and save folder.
3. Select **Download Video**. Additional videos will wait in the queue.

## Build from source

### Linux

On Debian Forky/Sid with Node 24, install a C++20 compiler, CMake, Make, `pkg-config`, and development packages for X11, Xft, Fontconfig, libcurl, libjpeg, `libnode-dev`, and `libuv1-dev`. Then run:

```sh
make
./cryget-desktop
```

### Windows

Build in an MSYS2 UCRT64 shell with CMake, Ninja, GCC, Node.js, and libuv development packages:

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-nodejs mingw-w64-ucrt-x86_64-libuv
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DNODE_ROOT="$MINGW_PREFIX"
cmake --build build
ctest --test-dir build --output-on-failure
./build/cryget-desktop.exe
```

The repository also provides `scripts/build-windows.sh` for cross-compilation with MinGW-w64 and NSIS, and `scripts/build-release.sh` for building the release installers.

Run the automated tests on Linux with `make test`.

## Current scope

crYGet supports MP4 streams that YouTube exposes to its player. Some videos may be unavailable, including those that require special authorization, use DRM, or rely on player behavior that crYGet does not yet support. YouTube player changes can also affect downloads.

## Reporting issues

When reporting a problem, include your operating system, the steps to reproduce it, and the error shown by the application. Use **Open Log Directory** to find the diagnostic log. Check the log for local file paths before sharing it.

## Third-party components

crYGet embeds V8 through the Node.js embedding library and bundles [Acorn](https://github.com/acornjs/acorn) for player-script parsing. It combines MP4 streams with its own C++ code; the Node.js command is not launched.

## Screenshots

### Windows

The link input and quality controls:

![crYGet link input on Windows](screenshots/windows-links.png)

A video download in progress:

![crYGet download progress on Windows](screenshots/windows-download-progress.png)

### Linux

The desktop interface, with the language menu open:

![crYGet language menu on Linux](screenshots/linux-language-menu.png)



## Build and release verification

CMake is the build definition used by CI and packaging. Both platforms run CTest; Windows also installs, launches and uninstalls the installer, and checks the portable ZIP. Linux installs the Forky package and runs its installed self-test. See [release engineering](docs/RELEASE_ENGINEERING.md) for version rules, toolchain pins and remaining manual checks.

While a playlist is loading, the download button becomes Cancel. Cancel discards the entire pending batch, even if parsing finishes before the next UI update. The input, destination and quality are captured when loading starts. Queue controls remain usable; invalid input, transport errors and lists without accessible videos are reported separately.
