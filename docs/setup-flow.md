# First-time setup

What a person sees between unboxing the bridge and seeing their robots. The pages used after that are in [settings-page.md](settings-page.md).

A bar shows five steps: **Wi-Fi, Password, Account, Robots, Home App**.

| Screen | Where | Step | Purpose |
|---|---|---|---|
| `welcome` | hotspot | – | What the five steps are |
| `wifi`, `pw`, `connecting`, `error` | hotspot | 1 | Choose the home network, join it, see what went wrong |
| `joined` | hotspot | 1 | The bridge's new address, and the way there |
| `protect` | home network | 2 | Make an admin password, or go without |
| `signin`, `code` | home network | 3 | Sign in to Roborock |
| `pick` | home network | 4 | Choose the robots |
| `choose` | home network | 5 | HomeKit, Matter or neither; with Matter, which robot |
| `pair` | home network | 5 | The pairing code; left out when neither is chosen |
| `done` | home network | – | What was set up |

## On the hotspot

A bridge without a Wi-Fi network opens the hotspot `ChiriBridge32-XXXX`. Joining it brings up the page (captive portal). **Only Wi-Fi happens there.** The hotspot stays up while the bridge joins, so the page can say how it went: a wrong password, a network that isn't there (the bridge takes 2.4 GHz only), or no address from the router.

Then the page shows the bridge's address. The person takes the phone back to the home network, and the page goes on there by itself where it can.

The hotspot goes off 5 minutes after setup, or 30 minutes after the bridge joined.

### Wi-Fi from the installer

A bridge flashed from the [website](firmware-update.md#first-install-from-the-browser) can be told the network over USB (Improv). The installer then links to the bridge's address, and setup goes on at `protect`. When that doesn't work, the hotspot is there as usual.

## Protect

The admin password comes first, because every later page can see or change the account and the robots. It can't be made over the hotspot, where anyone nearby could be first. It can be declined, after a warning; then everybody on the home network can open the page. [Settings](settings-page.md#admin-password) changes it later.

## Account

The e-mail address of the Roborock app, then a code by e-mail or the password. What is typed goes to Roborock only, and the page says so before the button. The bridge keeps what Roborock gives it in return, never the password.

- When Roborock doesn't tell where the account lives, the page asks for the region.
- A code can be asked for again after 45 seconds. It is never sent by itself after the sixth digit.
- The step can be skipped. The bridge then has no robots until somebody signs in from Settings.

## Robots

Every robot of the account, those shared by others too. What the bridge can't use is listed apart, with the reason. Six at most.

## Home app

HomeKit shows every robot as a fan with switches and sensors ([homekit.md](homekit.md)). Matter shows one robot, as a robot vacuum ([matter.md](matter.md)). With **Off**, nothing is paired and the robots are controlled on the page only, and over MQTT if it is turned on; `done` comes next. The choice can be changed later, under Smart Home App in [Settings](settings-page.md). The page draws the QR code itself.
