# Using your computer away from home

The *host* is the computer you control; the *client* is the one in front of you. There is no relay server: video goes
straight from one to the other, so the client must be able to reach the host.

**Pair at home first,** on the same network: the host refuses new devices from the internet, and may take a WireGuard
connection for one ([pair_from_internet](../sunshine/docs/configuration.md#pair_from_internet)). Then choose one way:

| Way | Needs | Good to know |
|---|---|---|
| [Open ports](#open-ports) | A router you control and a public address | No extra app; does not work behind CGNAT over IPv4 |
| [Tailscale](#tailscale) | An account | Works on almost any network; may relay |
| [ZeroTier](#zerotier) | An account | Works on almost any network; may relay |
| [WireGuard](#wireguard) | One open UDP port on one side | No account; you manage the keys |

If unsure, use Tailscale: it has the fewest steps.

## What the app shows

Each computer in the list shows how the client reaches it. *View Details* explains it.

| Text | Meaning |
|---|---|
| Local network | Same network, no VPN |
| Internet (IPv4) or (IPv6) | Straight over the internet |
| Through a VPN | The traffic enters a VPN on this client; its name appears when known |
| Not reachable | No known address answered. The details give the likely reason and what to do |
| Not checked | No answer yet, or the route could not be identified |

Limits of this check:

- It cannot see whether a VPN relays the traffic. A relay works but adds delay.
- A VPN that runs on the router, not on the client, looks like a direct connection.
- It does not test the stream. A network can answer and still block the video, which uses UDP.

*Copy Network Report*, in the menu of a computer, copies how often your streams worked over each kind of path and where they
failed. It covers all your computers and [names none](../PRIVACY.md#what-stays-on-your-computers).
*Not reachable* counts new windows whose computer never answered, also when it was only off. Not counted: a computer that
the list already shows as offline, and a window closed while it was still connecting.

## If a paired host stays offline

The client recognizes a host by its key, not by its name, and never opens one whose key changed. Paired hosts with
Sunshine's own certificate need nothing. Otherwise:

- **The host has a new key**, for example after a reinstall: delete it from the list, add it and pair again.
- **You gave the host a certificate from a certificate authority:** this computer must trust that authority, and you must add
  the host by the name in the certificate, not by its IP address. If you paired with an older version and the certificate
  was renewed since, add the host again once; there is no new PIN. Our Android app counts only the
  authorities that come with Android: with one you installed yourself, delete the host and pair again after each renewal.
- **Two hosts share a certificate**, such as cloned machines or two Sunshine instances: only one of them can be used. Give each
  its own ([cert](../sunshine/docs/configuration.md#cert), [pkey](../sunshine/docs/configuration.md#pkey)).

## If the connection drops

After 2 seconds without video the stream shows "No video from the host". If the network is gone, the client closes the
window and opens the stream again by itself, also over another network or address, for about 2 minutes. If a game ended in
the meantime, it is not started again. Closing the window stops the attempts. A stream that the host or another device
ends stays closed, and the attempts never wake a sleeping host.

The exception is a person who signs out of Windows on the host: the client opens the stream again in the same way, on the
sign-in screen. This needs the installed host, whose service starts it again, and a stream of the desktop or a monitor.

Limits:

- On Linux without a desktop environment, a stream opened from the client's own screens is not opened again; you see the
  error instead. The client still holds the display, which a new stream would need.
- If only what this computer sends gets lost and video still arrives, the host ends the stream after a while. That looks
  like a stream ended on purpose, so the client shows an error instead of reconnecting.
- A stock Sunshine host doesn't always say that it ended a stream. If it had sent neither video nor sound for 8 seconds,
  for example with its monitor off and nothing playing, that looks like a lost network and the stream opens again.

If the network is too slow for any picture to arrive, the client tries again at half the quality and says so. The next
reconnection after 30 seconds of video, or a switch to another monitor, goes back to the quality you chose.

## Open ports

Turn on *Allow connections from the internet* in the host's network settings, then restart the host program: the router may open the
ports by itself. Otherwise forward these to the host:

- TCP 47984, 47989 and 48010
- UDP 47998, 47999 and 48000

These are for the default base port, 47989; another one moves them all by the same amount. **Do not forward 47990:** it is
the host's settings page.

- **After a crash:** the host closes its UPnP ports when it exits. After a crash the router closes them within an hour,
  except a router that only makes permanent entries. There, start the host again and quit it normally before you turn the
  switch off, or delete the entries that start with "Sunshine" in the router's settings.
- **CGNAT:** if the router's own internet address starts with 100.64 to 100.127, or is a private one (10., 172.16 to 172.31,
  192.168.), the provider shares the public address and forwarding cannot work over IPv4. Use a VPN.
- **Changing address:** most home addresses change from time to time. Use a dynamic DNS name, or a VPN.

## Tailscale

1. [Create an account and install it](https://tailscale.com/kb/1017/install) on the host and on the client, signed in to the
   same network. It runs on [Windows, macOS, Linux, Android and iOS](https://tailscale.com/kb/1347/installation).
2. Find the [host's address](https://tailscale.com/kb/1033/ip-and-dns-addresses) in the Tailscale app. It is in the
   100.x.y.z range and stays the same while the device remains registered.
3. [Add the host](#add-the-host) with that address.

Connections start through a Tailscale relay and move to a direct path when one is possible. `tailscale status` on the client
shows `direct`, `relay` or `peer-relay`. All are end-to-end encrypted; the difference is
[performance](https://tailscale.com/kb/1257/connection-types).

## ZeroTier

1. [Create an account and a network](https://docs.zerotier.com/start/), and copy its 16-character network ID.
2. Install ZeroTier on the host and on the client and join that network.
3. Authorize both devices in the web console. They stay disconnected until you do.
4. [Add the host](#add-the-host) with the managed IP the console lists for it.

Most traffic goes directly between the devices. When that is impossible, ZeroTier
[relays it, free but slow](https://docs.zerotier.com/protocol/), still end-to-end encrypted.

## WireGuard

WireGuard has no account and no relay of its own: the two sides
[exchange public keys](https://www.wireguard.com/) and one must be reachable over UDP. With CGNAT on both sides, use
Tailscale or ZeroTier.

1. [Install it](https://www.wireguard.com/install/) on both. Many routers can also be the WireGuard server.
2. Create a [key pair](https://www.wireguard.com/quickstart/) on each side and give each the other's public key.
3. Forward the WireGuard UDP port on the reachable side's router, and set its public address or dynamic DNS name as the
   other side's `Endpoint`.
4. Set `AllowedIPs` to the other side's VPN address only, so that the rest of your traffic stays out of the VPN.
5. If the side without the open port is the host, set `PersistentKeepalive = 25` on it, so that its router
   [keeps the path open](https://www.wireguard.com/quickstart/).
6. [Add the host](#add-the-host) with its VPN address.

## Add the host

Automatic discovery searches only the local network. In the client, choose *Add PC manually* and enter the host's address.

**Phones and tablets:** the stock Moonlight apps for Android and iOS work the same way. Install the VPN app on the phone, turn
it on, and add the host by its VPN address.

## Account (not available yet)

The desktop client, the Android app and the host's settings page have an optional account, hidden until
[its server](../mailbox/README.md) is published. It helps your devices find each other, and
can connect them [without open ports](#without-open-ports). Where that doesn't work, you still need one of the ways above.

- **Create it** in the settings of the client or of the Android app, under *Account*. You get five words, to write on paper, and a recovery code, to
  print. There is no e-mail and no password, and nobody can give them to you again. Keep the two apart: whoever has both can
  control your computers.
- **Add a device:** a device in the account shows a code, you type it on the new one, compare six digits on both and type the
  five words. On a computer that you want to control, type it on its settings page, under *Troubleshooting*, *Account*.
- **Remove a device** that you lost, with the five words. A computer that is off still lets that device in until it is on and
  has the new list. *Hide* only takes the notice away: the client still tries to tell it each time you open the list of
  computers.
- **Leave at the computer,** in the same place: the devices that the account added there lose access and their streams end;
  those paired with a PIN stay. The ones that you limited or switched off stay in the list, switched off, and get your choice
  back if the computer joins again. If you remove one from the list, it would come back with full access; the page warns you.
  Your other devices still list the computer until you remove it there.
- **All devices lost:** *I lost my devices* on a new one asks for the recovery code and the five words, and one of your
  computers has to be on.
- **After the app closed too early:** it shows the recovery code again at the next start, until you say that you have it. It
  can't show the five words again. If you don't have them, leave the account and create a new one. While no other device is in
  it, the Android app offers to start again with new words, as Android often ends apps in the background.
- **On Android** the account's screens stay out of screenshots and of the recent apps. The recovery code is printed or saved
  through Android's own windows, which offer only places on the phone or on a USB stick, not a cloud.

[What its server sees](../PRIVACY.md#the-optional-account-not-available-yet).

### Without open ports

When no address of the computer answers, a device of the account asks it for a direct connection: both send to each other at the
same moment, so that each router takes the other's packets for answers.

- **Turn it on** with *Allow connections from the internet* on the host, off by default. The router may refuse to open its ports.
- **It counts as the internet,** although it reaches the host from the computer itself: the stream is always
  encrypted, and new devices can't pair through it unless you allowed that. It never reaches the settings page.
- **While one is open,** and for half a minute after it, programs on the host computer that connect to the host count as the internet too.
- **It doesn't work** on networks that block UDP or, with IPv4, whose router uses another port for each destination, as some mobile
  networks and offices do. A VPN does.
- **Between some routers** the first attempt fails and the next one, about a minute later, works: the other side then sends first.

## Invitation links (not available yet)

To let a friend in without reading a PIN from their screen first. Like the account, they are hidden until its server
is published, and the page that they open too, but they need no account. A link opens no path through a router: a friend on another network still needs *Allow
connections from the internet* on, and a router that opens the ports, or one of the ways above.

1. On the host's settings page, under *PIN*, choose *Make a link* and send it to your friend. There is one link at a time. It
   ends after 24 hours, when you cancel it, or when the host program restarts.
2. Your friend opens it in the app, which shows a number of four digits. Let them tell it to you in a call, where you know
   the voice: the name beside a request is only what the other side wrote.
3. The request appears where PIN requests do, as *Invitation link*. Choose what the friend may do and until when, and type the
   number within 5 minutes. A wrong number ends the request, and your friend has to ask again.

- Up to four requests wait at a time. They take no place from devices that pair with a PIN.
- **Cancelling the link** removes nobody whom you approved. Remove them in *Troubleshooting*, like any other device.
- **Your friend's app says approved, but nothing arrived here:** they are at another computer, and should close it.

### Opening an invitation

In the desktop client:

1. Open the link, or paste it in *Add PC manually*. You will see *their* computer, so go on only if you know who sent it.
2. Press *Ask* and tell the four digits to the computer's owner, who types them there. Keep the window open: closing it stops the
   request, and the number is valid for 5 minutes.
3. Once they let you in, the computer is in your list like any other.

In our Android app the steps are the same. You may switch to another app to send the number, but closing the screen ends the
request, and Android may pause it while the app is in the background.

An invitation opens no path through a router. If the app says that the computer let you in but can't be reached, both of you
need one of the ways above, such as [Tailscale](#tailscale). If the computer sent no address to try, it is not in the list:
[add it](#add-the-host) by its VPN address and pair with a PIN.

[What the server and the owner see](../PRIVACY.md#invitation-links-not-available-yet).

## Gestures on a phone

In our own Android app (in development, [test build](../README.md#installers)). *Use the touchscreen as a trackpad* in its
settings, on at first, chooses between the two modes.

| | Trackpad | Direct touch |
|---|---|---|
| Move the pointer | one finger; faster goes farther | |
| Click | tap | tap |
| Right click | tap with two fingers | long press |
| Drag | double tap and hold | move one finger |
| Scroll, both ways | two fingers | two fingers; moves the picture while zoomed |
| Zoom | pinch | pinch |
| Keyboard | tap with three fingers | tap with three fingers |

Zoom enlarges the picture on the phone only (Android 7 or later): it costs no data. In trackpad mode the view follows the
pointer. With the on-screen gamepad turned on, touches work as in stock Moonlight and there is no zoom.
