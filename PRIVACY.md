# Privacy

There is no account, no telemetry, no advertising and no server of ours. Picture, sound and input go straight from one of
your computers to the other. No program here checks for updates.

## Servers they contact

Any server sees your internet address and the time. This is what else each one gets, and how to avoid it.

### Desktop client

*Settings > Advanced Settings > Contact servers on the internet* turns all of these off. It is on by default. The gamepad
mappings are asked for as the app starts, so the first start contacts that server before you can choose.

| Server | When | What it gets | Without it |
|---|---|---|---|
| `stun.moonlight-stream.org`, of the Moonlight project | A computer is found on your local network or added by a local address | Nothing else | You may have to type the address for connecting from outside |
| `qt.conntest.moonlight-stream.org`, same project | Adding a computer or streaming fails, or you choose *Test Network* | Test packets on the ports a stream uses | The app can't say whether your network blocks streams |
| `moonlight-stream.org`, same project | The app starts | The date of your copy of the gamepad list, and your system's language | New gamepad models may lack a button layout |
| Discord, through its app on your computer | During a stream, if that app is running | The name of what you stream, and since when | Discord doesn't show it. It also has its own switch, *Discord Rich Presence integration* |

### Host

The host program contacts no server by itself, except to fetch a cover you picked. The other contacts are made by the
browser that shows its settings page. They have no switch, because each needs a click. Servers also get what a browser
always sends, such as its version and the address of the settings page.

| Server | When | What it gets |
|---|---|---|
| `raw.githubusercontent.com` | You search for a cover | The first two characters of the app's name, then which games match it |
| `images.igdb.com` | The covers found are shown, and you pick one | Which covers |
| `app.lizardbyte.dev`, and the sites that hold its pictures | You open *Featured* | Nothing else |
| `api.github.com` | You click *Refresh Drivers* in *Troubleshooting* | Nothing else |

*Allow connections from the internet*, off by default, asks your own router to open ports. The host then tells your paired
devices your public address.

### Android app

In development. It contacts `stun.moonlight-stream.org` and `android.conntest.moonlight-stream.org` for the same reasons as
the desktop client, and has no switch yet. Android's own backup, if you use it, can copy the list of your computers to your
Google account, but not the key that opens them.

### Not covered here

- The Windows client's `.exe` installer downloads Microsoft's Visual C++ runtime from Microsoft if it is missing.
- Links open in your browser, only when you click them.
- Programs you install yourself, such as a VPN or a gamepad driver, and the operating system have their own policies. The
  paid Virtual HID Broker checks its licence with `api.polar.sh`, which gets the licence key and the computer's name.

## What stays on your computers

- **Client:** its settings, the list of your computers with their addresses, its key, box art, and its last logs in the
  system's temporary folder.
- **Host:** its settings, a hash of the settings page's password, the devices you approved with the name you gave each, its
  log, and a record of who connected.

Nobody else gets the logs unless you send them. Look through one before you publish it: it can contain names and addresses.

On the local network the host announces the computer's name, so that clients can find it.

## What the host's owner sees about a guest

- The name the owner gave the device, its network address, its access, and when each stream began and ended. The host shows
  this for 90 days in *Troubleshooting* and erases it later, as it is used.
- What the guest does on the owner's computer, as anyone at its screen would, and what they type there.
- With full control, text and images the guest copies during a stream, unless the guest turns *clipboard* sharing off.
