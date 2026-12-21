# TailRemote fork

Use Git and the local GitHub CLI (`gh`). Never use the ChatGPT or Codex GitHub connector. In this checkout `origin` tracks LewisOrton/tailremote and `fork` tracks Igloczek/tailremote. Check the remotes before pushing.

Keep the upstream Linux portal, capture and input implementations. Plasma colors use the existing panel theme loader and watcher. Direct Network handles standalone sharing. Automatic LAN media for known Tailscale viewers must also work with the Direct Network listener disabled.

## Local checks

Run from the repository root. Choose the tests relevant to the change. The Linux host uses OpenSSL and disables embedded TailRTC tests, so build the standalone suite separately. The optional tray requires Qt 6 and KF6 StatusNotifierItem.

```sh
cmake -S linux -B .build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DTAILREMOTE_KDE_TRAY=ON -DTAILREMOTE_VERSION=2.4.0
cmake --build .build/linux
ctest --test-dir .build/linux --output-on-failure -R 'test_(panel|portal_pipewire|lan|host_media_wire|tailscale|peers_auth|local_auth|mdns|vaapi_hevc_geom|encoder_sw)'
cmake -S tailrtc -B .build/rtc -G Ninja -DCMAKE_BUILD_TYPE=Release -DTAILRTC_CRYPTO_BACKEND=openssl
cmake --build .build/rtc
ctest --test-dir .build/rtc --output-on-failure
node --test tests/*.test.mjs
```

Before a live check, confirm the installed host has zero connections and an empty sessions array. A second host needs a private settings directory because it writes a local authentication key alongside the settings. Use free ports and keep Tailscale Serve unchanged. Stop only the temporary process when finished.

```sh
scratch=$(mktemp -d)
export TAILREMOTE_SETTINGS_PATH="$scratch/settings.json"
echo '{"directNetwork":{"enabled":false}}' >"$TAILREMOTE_SETTINGS_PATH"
TAILREMOTE_UDP_PORT_RANGE=27490-27505 .build/linux/tailremote up --port 17442 --https-port 17443 --no-serve --web-dir "$PWD/web"
```

## macOS build over SSH

Use a temporary source tree with the sibling macos, shared, tailrtc, web and scripts directories. The dependency script builds Mbed TLS in the tree. If CMake is missing, prefix its command with `uv run --no-project --with 'cmake<4'`. Explicit SDK selection avoids a stale Command Line Tools SDK. Ad hoc signing works with a locked keychain and is for build verification only.

```sh
export PATH="/opt/homebrew/bin:$PATH"
bash tailrtc/scripts/build_mbedtls_min.sh
cd macos
TAILREMOTE_SKIP_WEBRTC=1 swift test --filter 'AutoLANTests|Direct.*Tests|TSAccessTUNTests|StatusBadgeAppearanceTests'
SDKROOT=$(xcrun --sdk macosx --show-sdk-path) SIGN_IDENTITY=- bash build.sh --release
```
