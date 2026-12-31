# The page after setup

Four tabs: **Robots**, **MQTT**, **Settings** and **Logs**. With one robot the first tab is that robot.

## Robots

A list with each robot's picture, state and charge. A robot's page has, from the top: what it is doing, its map, the rooms, areas or place to clean, how it cleans, routines, and the ways to its dock, parts, schedules, history, floors, rooms, settings, Apple Home, details. Three buttons stay at the bottom: Stop, Dock, and one that is always the next sensible thing.

- **Nothing pretends.** A button says "Starting…" until the robot reports it. After that long without an answer the page says so.
- **The map says how old it is**, and why, when it isn't new: the Roborock app has it, the cloud can't be reached, the robot is offline.
- **Everything the map can do, the list below it can do too.**
- **What a model can't do isn't there.** What it can't do now is dimmed, with the reason.

Live video opens only after a button is pressed. Above the button stands where the browser will connect to and whom that disturbs. While it plays, the page is wider than any other: in landscape the picture is on the left and the pad on the right, so that both can be seen at once, on a phone held sideways too. Only the styles tell these layouts apart; the `<video>` element stays when the screen turns, or the picture would start again.

### Add to Home Screen

On a phone or tablet, a phone with a plus stands beside the language on the first tab. It opens the steps for adding the page to the home screen, in the words and with the marks of that browser. A page can't do it for the person: over plain `http` no browser offers it a way to ask.

It is on the first tab alone, the robot's page when there is one robot, because the icon keeps the address the page is open at. It isn't there on a computer, during setup, over the hotspot, in the page started from the home screen, or in browsers inside other apps (LINE, Facebook, Instagram), which can't add anything.

| Where | Steps | The icon then opens |
|---|---|---|
| Safari on an iPhone, iOS 26 and later | The menu by the address (three lines, or three dots on iOS 26), Share, Add to Home Screen, Add | The page like an app, full screen |
| Safari on an iPad or an older iPhone, other browsers on either | Share in the toolbar, Add to Home Screen, Add | The same |
| Chrome on Android | The menu, Add to Home screen or Install and create shortcut, Create shortcut if asked, Add | The page in the browser |
| Other browsers on Android | The browser's menu, then the entry that adds the page or creates a shortcut | Depends on the browser |

**The address.** When the page is open at the bridge's IP address, the sheet says that the icon would have to be added again if the bridge got another one, and offers the `.local` name instead. Only when that is tapped does the page look whether the phone finds the name. If so it moves there, asks for the admin password once more and opens the steps again; if not, it says so, and the steps go on with the address in use.

**The icon's name** is the one somebody gave the bridge, or ChiriBridge32.

Started from the icon on an iPhone, the page may ask for the password once and then stays signed in like the browser. A backup opens there as a file, with Share and Save to Files.

## MQTT

The broker, the topic and what goes there ([mqtt.md](mqtt.md)). The page says whether the bridge is connected, and if not, why.

## Settings

Groups: smart home, the Roborock account, the bridge. A green dot on the tab says that a new firmware version is there.

### Smart home app

HomeKit, Matter or **Off**, with what each is good for. Off leaves the page, and MQTT if it is on. A change asks first and restarts the bridge. The pairing code, and with Matter the robot it shows, have rows of their own, but not while it is off. What was paired stays paired for when it is turned on again.

### Name & network

The bridge's address (1 to 32 letters, digits and hyphens), the Wi-Fi network, a fixed IPv4 address, the time zone. A fixed address that can't be reached gives way to the router's after the button was held for 10 seconds.

### Admin password

Made, changed or removed here. Forgotten: hold the board's button (BOOT) for 10 seconds. That clears the password, ends every session, and nothing else.

### Usage statistics

The page asks once whether the bridge may share [usage statistics](usage-statistics.md): on the list of robots, in Settings, or on a robot's own page, whichever is opened first. It stays away from live video, the remote control, a robot that reports an error, an update, and anything else that is open. **Share** and **Don't Share** are the only answers. Closing it sends nothing and leaves a card under the robots, or at the top of Settings while there is one robot. **Details** shows what this bridge would send.

**Settings > Bridge Information** has the switch, and the same view of what is sent.

## Logs

The last lines, and new ones as they come. English in every language, so that a report can be read by anybody.

### Settings backup

A file with all settings, for this bridge or another one. It holds the Wi-Fi and MQTT passwords, so the page asks before it saves it. The Roborock sign-in, the robots' keys and a remembered camera pattern aren't in it. A bridge that is signed in to the same account keeps its own; any other one asks to sign in, and then the robots connect. A file from a newer version keeps what this one doesn't know.

### Erase all settings

Forgets everything the bridge knows and starts setup again. The robots, their maps, schedules and the Roborock app don't change.
