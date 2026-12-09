# TIFF to PNG16 (48-bit Display P3)

Offline, hardware-accelerated Android converter built for turning 16-bit TIFF exports (such as Adobe Lightroom Android) into **48-bit (16-bit/channel) Display P3 lossless PNGs** with zero cloud uploads.

## Features
- **48-bit Display P3 PNG Output:** Preserves native Display P3 pixels or converts ProPhoto RGB / Adobe RGB / sRGB TIFFs into Display P3 with embedded `iCCP` and `cICP` color tags.
- **ARM64 NEON Accelerated:** Multithreaded C++17 native engine (`arm64-v8a`, 16 KB page-aligned) with zlib level-4 lossless compression.
- **Smart Defaults:** Automatically skips existing PNGs, deletes the source TIFF after conversion, and handles tiled TIFFs and EXIF orientation.
- **Background Service & Intents:** Supports Android Share Sheet, "Open with", whole-folder batching, and persistent output folders.
- **Monochrome AMOLED UI:** Minimalist `#000000` grayscale interface with tactile keycap buttons and typewriter logs.

## Build
Built automatically via GitHub Actions (`.github/workflows/build.yml`) targeting **Android 16 (API 36)**, **NDK 28**, **CMake 3.22.1**, and **Gradle 8.14.8**. Download the latest APK from the **Actions** tab artifacts.
