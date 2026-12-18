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
