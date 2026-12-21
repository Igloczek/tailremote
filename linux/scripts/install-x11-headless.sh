#!/usr/bin/env bash
# Build and install the X11 TailRemote host on a headless Debian/Ubuntu
# machine whose screen is an Xvfb started by another program.
#
# Run from a checkout of this repository, as the user who owns the Xvfb:
#   linux/scripts/install-x11-headless.sh
# It needs sudo (apt, /usr/local, the render group and Tailscale Serve).
#
# Environment:
#   TAILREMOTE_X11_UNIT   systemd user unit whose Xvfb to prefer (default iglo.code.service)
#   TAILREMOTE_HTTPS_PORT tailnet HTTPS port (default 7443)
#   SKIP_APT=1            do not install packages
set -euo pipefail

REPO=$(cd "$(dirname "$0")/../.." && pwd)
BUILD=${BUILD_DIR:-$REPO/linux/build-x11}
UNIT=${TAILREMOTE_X11_UNIT:-iglo.code.service}
HTTPS_PORT=${TAILREMOTE_HTTPS_PORT:-7443}
LOCAL_PORT=7442

if [[ ${SKIP_APT:-0} != 1 ]]; then
    sudo apt-get install -y -q \
        cmake ninja-build gcc pkg-config libssl-dev \
        libwayland-dev wayland-protocols libpipewire-0.3-dev libsystemd-dev \
        libx11-dev libxext-dev libxtst-dev libxrandr-dev libxfixes-dev libxdamage-dev libxft-dev \
        libopenh264-dev xclip xvfb fonts-dejavu-core
fi

cmake -S "$REPO/linux" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release -DTAILREMOTE_X11=ON
ninja -C "$BUILD" tailremote

sudo install -Dm755 "$BUILD/tailremote" /usr/local/bin/tailremote
sudo install -Dm755 "$REPO/linux/scripts/tailremote-x11-follow" /usr/local/bin/tailremote-x11-follow
sudo rm -rf /usr/local/share/tailremote/web
sudo install -dm755 /usr/local/share/tailremote/web
sudo cp -a "$REPO/web/." /usr/local/share/tailremote/web/

# VA-API needs the render node. Group membership applies from the next start of
# the user manager (reboot); the ACL gives access to the running one right away.
for node in /dev/dri/renderD*; do
    [[ -e $node ]] || continue
    if ! id -nG | tr ' ' '\n' | grep -qx render; then
        sudo usermod -aG render "$USER"
    fi
    sudo setfacl -m "u:$USER:rw" "$node" || true
done

install -Dm644 "$REPO/linux/packaging/x11/tailremote-x11.service" \
    "$HOME/.config/systemd/user/tailremote-x11.service"
sed -i "s|^Environment=TAILREMOTE_X11_UNIT=.*|Environment=TAILREMOTE_X11_UNIT=$UNIT|; \
        s|--https-port [0-9]*|--https-port $HTTPS_PORT|" \
    "$HOME/.config/systemd/user/tailremote-x11.service"
systemctl --user daemon-reload
systemctl --user enable tailremote-x11.service
systemctl --user restart tailremote-x11.service

if [[ $(loginctl show-user "$USER" -p Linger --value 2>/dev/null) != yes ]]; then
    sudo loginctl enable-linger "$USER"
fi

# Add only the tailnet-only HTTPS entry for TailRemote. `tailscale serve --https=N`
# changes the handlers of that one port and leaves the other ports and Funnel alone.
# Never enable Funnel for TailRemote.
if tailscale serve status --json 2>/dev/null | grep -q "\.ts\.net:$HTTPS_PORT\""; then
    echo "Tailscale Serve already has :$HTTPS_PORT; left as it is."
else
    sudo tailscale serve --bg --https="$HTTPS_PORT" "http://127.0.0.1:$LOCAL_PORT"
fi
tailscale serve status

sleep 3
/usr/local/bin/tailremote status || true
