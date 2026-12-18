# TailRemote on KDE Plasma

See the [Linux host guide](../linux/README.md) for portal requirements. Viewing the device list or checking status does not request screen access. Connecting starts the upstream RemoteDesktop session. Disconnecting stops physical capture. Virtual displays follow the upstream lease policy.

## Automatic LAN media

Use the usual Tailscale Serve URL on and off the local network. Signaling
stays on Serve. For a known tailnet viewer the Linux host advertises private
IPv4 addresses on active physical network interfaces ahead of its Tailscale
address. Tailscale's current peer endpoint helps rank interfaces when possible.
The browser's ICE checks decide which route works. A relay or a missing
endpoint in Tailscale status alone cannot rule out a working LAN route.

WebRTC media and input remain encrypted. The session can use the LAN when
both devices can exchange UDP on the same subnet. Otherwise ICE can select
Tailscale. Direct Network is independent and defaults on when Tailscale is absent.
The viewer shows **LAN** in stream details when browser statistics expose
a selected private host candidate and the server reports a tailnet path.

### Restrictive firewalls

By default Linux picks ephemeral UDP ports. To limit inbound LAN media to a
small port range, choose unused ports outside the system's ephemeral range
and set the host environment before starting it. For example, run
`TAILREMOTE_UDP_PORT_RANGE=27490-27505 tailremote up` or add this drop-in
with `systemctl --user edit tailremote-host.service` and restart the service.

```ini
[Service]
Environment=TAILREMOTE_UDP_PORT_RANGE=27490-27505
```

Allow inbound UDP for this range only on the trusted LAN interface, ideally
from the viewer's reserved IPv4 address. For example, on a host using UFW
with a known viewer at `192.168.1.20` on `wlan0`, the rule would be
`sudo ufw allow in on wlan0 from 192.168.1.20 to any port 27490:27505 proto udp`.
Keep the existing Tailscale TCP and UDP rules. No LAN HTTP port or router
port forwarding is needed. If all ports in the range are busy the session
can still use an ephemeral port over Tailscale. Both bounds must be decimal
ports from 1024 through 65535, in ascending order or equal.

## Plasma tray and colors

The panel reads window, view, text and selection colors from KDE's
`kdeglobals` and follows changes while open. An explicit `--theme` takes
precedence. The host can run without Qt.

Build the optional tray with `-DTAILREMOTE_KDE_TRAY=ON` (Qt 6 Widgets,
Qt 6 DBus and KF6 StatusNotifierItem). On Arch run
`TAILREMOTE_KDE_TRAY=ON makepkg` in `linux/packaging/arch`. Install the
package, then add `/usr/bin/tailremote-tray` to Plasma Autostart or copy
`/usr/share/tailremote/tailremote-tray.desktop` to
`~/.config/autostart/`. Click TailRemote to show or hide the device list.
Closing the panel or quitting the tray leaves the host running. Plasma's
separate Remote Control indicator ends the screen-sharing session.

While a portal session is open the tray icon becomes passive so Plasma can
show its own sharing indicator. It returns when the last portal session closes.
