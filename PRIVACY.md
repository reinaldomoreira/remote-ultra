# Privacy

The privacy policy of Remote Ultra: its host, desktop client and Android app.

There is no telemetry and no advertising, and nothing needs an account. Picture, sound, input and files go straight
from one of your computers to the other. The one server of ours helps the devices of an
[optional account](#the-optional-account) find each other, and is contacted only if you use one.

## Servers they contact

Any server sees your internet address and the time. This is what else each one gets, and how to avoid it.

### Desktop client

*Settings > Advanced Settings > Contact servers on the internet* turns all of these off, except in stream windows that are
already open. It is on by default, so the first start asks for the gamepad list before you can choose. The Windows
installer asks first: its choice counts for every user of the computer who hasn't changed the switch in the app, except in
portable copies.

| Server | When | What it gets | Without it |
|---|---|---|---|
| `stun.moonlight-stream.org`, of the Moonlight project | A computer is found on your local network or added by a local address | Nothing else | You may have to type the address for connecting from outside |
| `qt.conntest.moonlight-stream.org`, same project | Adding a computer or streaming fails, or you choose *Test Network* | Test packets on the ports a stream uses | The app can't say whether your network blocks streams |
| `moonlight-stream.org`, same project | The app starts | The date of your copy of the gamepad list, and your system's language | New gamepad models may lack a button layout |
| `github.com` and `githubusercontent.com` | Once a day while the app shows your computers, unless this one is in a stream, and when you agree to an update. Only the installed Windows version (x64) and the single app for macOS, which so far only tells you of a newer version | Nothing else | You must look for new versions yourself. It also has its own switch, *Look for a newer version once a day* |
| Discord, through its app on your computer | During a stream, if that app is running | The name of what you stream, and since when | Discord doesn't show it. It also has its own switch, *Discord Rich Presence integration* |

With the [optional account](#the-optional-account) there are two more: the account's server, described there, and
`stun.cloudflare.com`, of Cloudflare, on whose computers that server runs. The app asks it for this computer's public
address when none of the addresses of a computer of the account answers, and when a stream window opens to one that was
reached this way: once a minute at most for each computer, but again after 5, 10, 20 seconds and so on, up to every 5 minutes,
if that didn't reach the computer or may not have, and within the minute if a direct connection opened and was lost. It gets
nothing else. The other computer gets that address, sealed, and both then send each other packets directly. Without it, a
computer whose router opens no port needs a VPN.

The app keeps trying every address saved for a computer, including a public one that may have changed since.

### The optional account

Its server is `remote-ultra.reinaldomoreira.com.br`. Until you create, join or recover an account, the programs never contact it.

- **Who runs it:** we do, on Cloudflare. It passes sealed messages between your devices that are online, and has no list of
  users. It asks for no name, e-mail or password.
- **When the desktop client and the Android app contact it:** only on a device that is in an account, or while you add or
  recover one: when you open the list of your computers, connect to one, or change the account, and when one of them stops
  answering. One that is off is asked for again after 5, 10, 20 seconds and so on, up to every 5 minutes, while the desktop
  client is open or the Android app is on the screen.
- **When the host contacts it:** while its computer is in an account, it stays connected, so that your devices find it. Windows
  may then fetch from Microsoft the certificate authority of our server, as it does for any program, if it doesn't have it yet.
- **When the host asks `stun.cloudflare.com` for its own public address:** only when a device of the account can't reach it at any
  address and asks for a direct connection, and only with *Allow connections from the internet* on. Cloudflare sees the
  internet address and the time. The host gives that address to that device in a sealed message. Picture, sound, input and
  files then go straight between the two, encrypted.
- **What it sees:** internet addresses, times, the size of the messages, the public key of the device that sends, and which
  of its mailboxes send to and answer each other. So it can tell which devices belong together.
- **What it can't see:** the messages, the names of your devices, your words, or picture, sound, input and files, which never
  pass through it. It writes no message or address to a disk or log.
- **Without it:** the client's *Contact servers on the internet* turns it off too; on the host, leave the account. Computers you
  already have in the list keep working.

### Invitation links (not available yet)

They use the same server as the account, without needing one, and stay hidden until the page of the links is published.
Once it is:

- **When the host contacts it:** only while a link you made is live, which is 24 hours at most, and for up to 2 minutes after it
  ends if you had just approved someone, so that their app gets the answer.
- **When the app of a friend contacts it** (desktop client or Android): only after they press *Ask* on an invitation, then about every 5 seconds until the
  computer's owner decides, they leave the window or 5 and a half minutes have passed.
- **What it sees:** internet addresses, times, the size of the messages, and an address made for that link alone.
- **What it can't see:** the messages, the names, the number, the link or its key.
- **The link itself** holds that key, so whoever gets the link can ask for access. The page it opens is on GitHub, which sees the
  visit, but not the part after `#`. Asking gives nothing: you approve, with the number that your friend tells you.
- **What the computer's owner gets:** the name of the friend's device, its certificate and internet address, and what they type or
  copy there once they are in.
- **Without it:** *Contact servers on the internet* in the app turns it off too. Being added with a PIN needs no
  server.

### Host

The host program contacts no server by itself, except to fetch a cover you picked and for [the account](#the-optional-account), if you use one. The other contacts are made by the
browser that shows its settings page. They have no switch, because each needs a click. Servers also get what a browser
always sends, such as its version and the address of the settings page.

| Server | When | What it gets |
|---|---|---|
| `raw.githubusercontent.com` | You search for a cover | The first two characters of the text you search, then which games match it |
| `images.igdb.com` | The covers found are shown, and you pick one | Which covers |
| `app.lizardbyte.dev`, and the sites that hold its pictures | You open *Featured* | Nothing else |
| `api.github.com` | You click *Refresh Drivers* in *Troubleshooting* | Nothing else |

*Allow connections from the internet*, off by default, asks your own router to open ports. The host then tells your paired
devices your public address. With an account, it also lets the devices in it connect
[without open ports](#the-optional-account).

### Android app

In development. It contacts `stun.moonlight-stream.org` and `android.conntest.moonlight-stream.org` for the same reasons as
the desktop client. *Settings > Advanced Settings > Contact servers on the internet* turns both off; it is on by default.
Android's cloud backup gets neither the list of your computers nor the key that opens them, nor anything of an
[account](#the-optional-account).

*With an account*, which uses the same server as [in the desktop client](#the-optional-account): if a computer of the account is on but answers at none of its addresses, the app asks
`stun.cloudflare.com`, of Cloudflare, for this phone's public address and port: once a minute at most for each computer, but
again after 5, 10, 20 seconds and so on, up to every 5 minutes, if that didn't reach the computer or may not have, and within
the minute if a direct connection opened and was lost. It asks only while you look at the app, and sends nothing else. It
passes them on to that computer in a sealed message, and both then connect directly, encrypted. The same switch turns this
off; without it you need open ports or a VPN.

*Invitation links*: the same as in the desktop client, [described above](#invitation-links-not-available-yet). The same switch
turns them off.

### Not covered here

- The Windows installer downloads nothing.
- Links open only when you click them.
- Programs you install yourself, such as a VPN or a gamepad driver, and the operating system have their own policies.

## What stays on your computers

- **Client:** its settings, the list of your computers with their addresses, its key, box art, and its last logs in the
  system's temporary folder. On Windows, a crash also leaves a file there with part of the program's memory.
- **Client, only with an [account](#the-optional-account):** the keys of this device, the account's list
  of devices with their names, and what the recovery code is made from. The five words are never saved. On Android they are
  in a folder that neither a backup nor the move to a new phone takes. On a computer, *Save as a file*
  puts the recovery code where you choose, or in your Downloads folder where the app can't ask, as on Linux. Only
  your user can read it, if the drive has permissions, which a USB stick often doesn't. A service such as OneDrive or
  iCloud may copy that folder to its servers. Print the file and delete it, there too. On Android the code goes where you
  choose in Android's own window, or to the printing service of the printer you pick, which may use a server of its maker.
- **Client, the record of connections:** for each of the last 500 attempts to stream, when it was, the kind of path
  (local network, IPv4, IPv6, VPN, direct with no open ports or not reachable), how the host says its router is set up, whether it continued
  another stream, and how long the video took or where it failed, with the error number. It holds no name, address or
  identifier of a computer or network. It is the file `network-report.jsonl` in `%LOCALAPPDATA%\Remote Ultra\Remote
  Ultra` on Windows, `~/Library/Application Support/Remote Ultra/Remote Ultra` on macOS and `~/.local/share/Remote
  Ultra/Remote Ultra` on Linux, or in the folder of a portable copy; you can delete it whenever you like. The app never
  sends the file. *Copy Network Report* puts a summary on the clipboard, for you to paste where you want. Like any text
  you copy, it reaches a host that you then stream from if *Share clipboard with the host PC* is on.
- **Android app:** its settings, the list of your computers with their addresses, its key, the names of their apps with
  box art, and for each computer the time of the last copy it sent there. An image copied on the host is kept in memory, and
  passes through a file that is deleted at once when an app pastes it. When you set up a new phone from the old one, Android
  12 and newer can copy the list, but not the key. Logs go to Android's own log.
- **Host, invitation links:** a link and the requests that came through it stay in memory, and end with the program. Who you
  approve is kept like any other device.
- **Host, only with an account:** its keys there and the account's list of devices with their names.
- **Host:** its settings and key, a hash of the settings page's password and of the key with which
  the app manages it, the devices you approved with the name you gave
  each, its log, and a record of who connected.
- **The single app for macOS:** what client and host keep, and once you let the Mac be controlled, a login item that
  starts the host. [Removing the app](README.md#one-app-on-macos) leaves the settings.
- **Files you exchange** (not with the Android app, which can't yet): they arrive in the Downloads folder of the other computer and stay until you delete them. One that
  didn't arrive whole stays there as a hidden file, so that the transfer can go on; the next file that
  arrives there after 7 days removes it, or you can. If a stream is cut off
  during a transfer, the client also keeps the paths of the files still to send until the next stream of the same app or
  monitor. No list is kept of what was exchanged.

### How long, and how to delete it

Nothing reaches us but what you publish on our issue page and what passes through the account's server, which stores nothing,
so there is nothing else for us to keep, hand over or delete.
What the programs keep stays until you delete it, except where a time is given above or below:

- **Android app:** *Delete PC*, after a long press on a computer, removes it from the list. *Clear storage* in Android's
  settings of the app removes everything, and so does uninstalling it.
- **Account of Remote Ultra:** *Leave the account*, in its settings on each device, deletes the account's keys and list there. After
  the last device the account is gone; only the recovery code that you saved or printed is left for you to destroy.
- **Host:** removing a device on its settings page ends its access. The record of who connected goes back up to 90 days.
- **Client and host on a computer:** uninstalling leaves their settings and keys. [The README says](README.md#coming-from-moonlight)
  where the client has them; the host's are in its own configuration folder.

Nobody else gets the logs unless you send them. Do not publish one: it holds names, addresses and data of your connections.
The desktop client and the Android app leave the parameters of their requests out, and with them the keys of a stream. The host writes those
keys only when its log level is *Debug* or *Verbose*.

## What anyone who reaches the host can read

On the local network the host announces the computer's name, so that clients can find it. Anyone who can reach its port, on
that network or from the internet if you opened it, can also read this without being paired:

- the computer's name, and an identifier that stays the same
- the host's ports, and the video formats it can send
- the public address, if you typed one in the settings
- the computer's local address, and whether something is running, with the app's number but not its name. To a request it
  recognises as coming from the internet, the host always answers that nothing is running and leaves the address out.

## What the host's owner sees about a guest

- The name the owner gave the device, its network address, its access and when that changed, and when each stream began and
  ended. *Troubleshooting* shows this for up to 90 days, also after the device is removed; the host erases older entries as
  it adds new ones. It records the owner's own devices too.
- What the guest does on the owner's computer, as anyone at its screen would, and what they type there.
- With full control, the text or image on the guest's clipboard whenever they enter the stream window, even if copied
  before the stream, unless they turn off *Share clipboard with the host PC*. The Android app does the same while the stream
  is in front, but keeps what Android marks as sensitive, such as passwords from many password managers, and sends a photo
  without its location.
- With full control, the files the guest drops on the stream window or sends from its menu, with their names. Files the
  guest only copied are not sent, nor is their folder.
- With full control, the sound of the guest's microphone while they have it on. It is off at the start of every stream, and
  the guest turns it on in the stream menu. Any program on the host can record it meanwhile.

## What a guest can get from the host

With full control, whatever the host's user can open, and through the stream menu also the files copied on the host at
that moment. A guest with view or gamepad access can neither send files nor fetch or list them.

## Contact

Ask about privacy on the [issue page of the repository](https://github.com/reinaldomoreira/remote-ultra/issues). It is public:
leave out names, addresses and logs.
