# Matter

With Matter chosen as the platform, one robot appears as a robot vacuum in Apple Home, Google Home, Home Assistant and other apps that work with Matter. The bridge runs HomeKit, Matter or neither, never both at once; the choice can be changed later, which means pairing with the other one. While Matter isn't chosen, the bridge keeps its pairings.

- [Which robot](#which-robot)
- [What you can do](#what-you-can-do)
- [Cleaning modes](#cleaning-modes)
- [Rooms](#rooms)
- [Battery and errors](#battery-and-errors)
- [Names](#names)
- [What Matter can't show](#what-matter-cant-show)
- [Pairing](#pairing)
- [Resetting](#resetting)
- [For developers](#for-developers)

## Which robot

**One bridge shows one robot.** Apple Home wants every robot vacuum to be a Matter device of its own, and the bridge can be only one device. So it doesn't appear as a bridge with robots behind it: it appears as the robot.

- Unless you choose, it is the first robot that was added to the bridge.
- **Choosing another robot** restarts the bridge. No new pairing is needed: for the home app it is still the same device, now with the other robot's name, rooms and state. Its place in the app and its automations stay, so check that they still fit.
- If the chosen robot is removed from the bridge, the first of the others takes its place after a restart.
- The other robots stay on the bridge's own page and in [MQTT](mqtt.md). To have several robots in Apple Home, choose [HomeKit](homekit.md), or use one bridge for each robot.
- Matter starts once the bridge has a robot. Before that there is no pairing code.

## What you can do

Every app shows a robot vacuum in its own way and leaves out what it doesn't know. The bridge offers this:

| In the app | The robot |
|---|---|
| Start | Goes on with a clean that was paused or that a problem stopped, unless you [chose rooms](#rooms) since. Otherwise it cleans the rooms you chose, or the whole home |
| Pause, resume | Pauses, and goes on with the same clean |
| Stop | Stops where it is and stays there |
| Return to dock | Stops cleaning and returns |
| Identify | Makes a sound, so you can find it |

The app sees what the robot is doing: cleaning, paused, returning, charging, on the dock, emptying the dustbin, washing the mop, stopped, or [in need of help](#battery-and-errors).

- **The app follows your tap at once.** If the robot doesn't do what was asked, the app goes back after up to 20 seconds, or as soon as the robot refuses.
- **Washing the mop halfway through a clean** still counts as cleaning, as does a pause, so the clean can be stopped then. A robot that is back on its dock and charging doesn't, even if it means to go on later.
- Start is refused while the dock empties the dustbin or washes the mop.
- **When the robot doesn't answer**, the app keeps showing what was last known, because Matter has no way to say that a robot is out of reach. Commands fail then.

## Cleaning modes

The app offers the modes the robot has. They can be changed while it cleans, too.

| Mode | Offered for |
|---|---|
| Vacuum | Every robot |
| Mop | Robots that can mop without vacuuming |
| Vacuum and mop | Robots that set the water themselves |
| Custom for each room | Robots that keep settings for each room; you make those in the Roborock app |
| Smart | Robots that choose everything themselves |

- Apps name and sort modes by what they do, not by the bridge's names. "Custom for each room" can therefore look like a second "Vacuum and mop".
- Changing the mode keeps suction and water where the new mode allows. Their strengths can't be chosen over Matter; use the bridge's page or the Roborock app.

## Rooms

The rooms are those of the map in use, with their names from the Roborock app.

- **Choose the rooms first, then start.** Choosing none, or all of them, cleans the whole home.
- Rooms can be chosen only while the robot isn't cleaning, and a clean that was paused counts as cleaning.
- **After a problem**, such as a robot that got stuck, start goes on with the clean it had. To have it clean something else, choose other rooms first: a new choice ends the old clean.
- The choice stays for the next clean, until you change it or the bridge restarts. A clean started in the Roborock app or on the bridge's page doesn't follow it.
- The order you choose them in is passed on to the robot, but the app decides what order it sends.
- **The current room** is shown only for a clean of a single room that was started through the bridge. The robot doesn't tell the bridge where it is otherwise.
- New and renamed rooms reach the app within a few hours, or soon after a restart, but not while the robot cleans. Two rooms with the same name get their number added, such as "Bedroom (17)", because Matter wants every name only once.
- **All rooms are on one map**, which the app may show as "Map". There is nothing to choose there.
- **In a home with several floors** the app has only the rooms of the floor the robot is on, still on that one map. When the robot changes floors, they are replaced, and automations that choose rooms of the other floor stop working.
- Rooms that are missing for a robot that was just added appear after a restart of the bridge.

Apple Home shows rooms from iOS 18.4 on.

## Battery and errors

The battery is shown in percent, with whether it is charging. Below 40% it counts as low, below 20% as critical.

Matter has names for the common problems, and the app shows those in its own words:

| In Matter | The robot reports |
|---|---|
| Stuck | Trapped, tilted, bumper stuck, wheels off the ground |
| Wheels jammed, brush jammed | A wheel, the main brush or the side brush |
| Dustbin missing, dustbin full | The same |
| Water tank empty, dirty water tank full | The tanks of robot or dock |
| Navigation sensor obscured | Laser, cliff, wall or floor sensors, camera |
| Can't find the dock | The dock wasn't found or gives no power |
| Can't reach the area | A no-go zone, an invisible wall or a carpet is in the way |
| Low battery | The same |
| Unable to complete the operation | Everything else |

Each comes with the robot's own number, for apps that show it: "Main brush jammed (Roborock error 5)". The bridge's page says what to do about it.

- **Starting again** is the way on once the problem is solved: the robot goes on with the clean it had. While the dustbin is missing or full, the water tank is empty or the battery is low, the first try is refused with that reason. Try again within a minute if the robot hasn't noticed yet that you fixed it.
- Only problems that stop the robot are errors in Matter. A dock that needs care while the robot rests or cleans is shown on the bridge's page only.

## Names

The robot tells the app its name on the bridge, Roborock as the maker, its model and its serial number (its ID in the Roborock account when it gives none). The firmware version is the bridge's.

- **Apple Home** ignores all names while pairing and calls it "Matter Accessory"; type the name there yourself.
- Apps that take over the name, such as Home Assistant, follow when the robot is renamed on the bridge. A name that an app writes itself is left alone.

## What Matter can't show

- More than one robot for each bridge.
- The map, live video, cleaning a zone or going to a point.
- Suction, water and route on their own, and how often a room is cleaned.
- Routines of the Roborock app.
- Emptying, washing and drying on request. The app shows the first two while they happen, and a robot whose mop is being dried as charging or on its dock.
- Brushes, filters and other parts that wear out.

All of these are on the bridge's page.

## Pairing

1. Choose Matter during setup. The bridge shows a QR code and an eleven-digit code.
2. In the home app, add a device and scan the code. The phone has to be on the same home network as the bridge.
3. The app says that the device is not certified, because the bridge has not been through Matter's certification. In Apple Home, choose **Add Anyway**.
4. Pick a room and a name.

- **A home hub is needed**: for Apple Home an Apple TV or a HomePod, for other apps the hub they ask for with Matter.
- **Several apps can have the robot at once.** Pair each of them with the code in the bridge's settings. The bridge has room for five pairings. Apple Home takes two: one for the home and one for the iPhone's own list of Matter accessories.
- **Pairing is open for 15 minutes** after the code is shown, and stays open while it is on the screen.
- Google Home adds uncertified devices only for people registered as developers of such a device, or in its trial program.
- The code belongs to this bridge. It is made at random when it is first needed and stays the same when the settings are erased.

A new address, a new Wi-Fi password, renaming, another robot, and updates of the bridge or the robot don't need a new pairing.

## Resetting

- **The robot is gone from the app but can't be added again**, or the other way round: remove the pairing in the bridge's settings, one app or all of them. If the robot is still in the app, remove it there first.
- **Removing the robot in an app** ends that app's pairing, as long as the bridge can be reached at that moment. The others keep theirs. After removing it from Apple Home, the iPhone's own entry stays under Settings, General, Matter Accessories.
- When the last pairing is removed, pairing opens by itself for 15 minutes.
- Erasing all settings ends every pairing, along with everything else.

With a new pairing the app starts afresh: its room, name and automations have to be set up again.

## For developers

The code is in [`components/chb_matter`](../components/chb_matter/README.md), built on Espressif's `esp-matter` 1.6.1. Commissioning is on the network only, without Bluetooth. The vendor and product ID are the test ones, `0xFFF1` and `0x8000`.

| Endpoint | Device type | Clusters |
|---|---|---|
| 0 | Root Node | The usual ones. Basic Information: `VendorName`, `ProductName`, `SerialNumber` and `NodeLabel` are the robot's |
| 1 | Robotic Vacuum Cleaner, Power Source | Identify, RVC Run Mode, RVC Clean Mode, RVC Operational State, Service Area, Power Source |

- **Mode numbers never change**, because controllers keep them. Run mode: 0 Idle, 1 Cleaning. Clean mode: 0 vacuum, 1 mop, 2 vacuum and mop, 3 custom, 4 smart. Custom has the tags of vacuuming and mopping only; smart has Auto as well.
- **Area IDs** are the numbers the robot knows its rooms by (segments).
- **The Maps feature is on**, because Apple Home shows no rooms without a map. `SupportedMaps` always has the same single entry, `MapID` 1 with the name "Map", and every area is on it, whichever floor the robot has loaded.
- **Starting with a job left**, paused or in an error, goes on with it. A `SelectAreas` that changed the selection since the robot last cleaned counts for more: those rooms are cleaned instead, or every room when none or all are selected and the job covered only a part of the home.
- **Run mode Cleaning** covers a job that is paused, on its way to the dock, or having its mop washed or dustbin emptied. It is Idle in an error, because Matter refuses Resume there and only a start leads on, and Idle while charging, because a robot sent home halfway may keep its job unfinished.
- `Resume` on the dock starts a clean: Apple Home's start button sends it when it believes the robot to be in the middle of a job.
- `ChangeToMode` answers with a generic failure when the robot doesn't answer, `InvalidInMode` while the dock is at work, and `DustBinMissing`, `DustBinFull`, `WaterTankEmpty` or `BatteryLow` for a robot in that error.
- `OperationCompletion` is sent when a clean ended well, with its duration.
- `NodeLabel` is written by the bridge as long as it holds what the bridge wrote there last.
- Setup code, discriminator and salt are in the `fctry` partition; the fabrics are in `nvs`.
