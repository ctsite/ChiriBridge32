# HomeKit

With HomeKit chosen as the platform, every robot on the bridge appears in Apple Home, and Siri, scenes and automations work with it. The bridge runs HomeKit, Matter or neither, never both at once; the choice can be changed later, which means pairing with the other one. While HomeKit isn't chosen, the bridge keeps its pairing, so it answers Apple Home again once HomeKit is back.

Apple Home has no robot vacuum for HomeKit accessories, so a robot is put together from what it does have: a fan that stands for the robot, its battery, and the switches and sensors you choose.

- [The robot](#the-robot)
- [What you can add](#what-you-can-add)
- [Rooms](#rooms)
- [Names](#names)
- [When something changes](#when-something-changes)
- [What HomeKit can't show](#what-homekit-cant-show)
- [Pairing](#pairing)
- [Resetting](#resetting)
- [For developers](#for-developers)

## The robot

| In Apple Home | The robot |
|---|---|
| Fan on | Starts cleaning the whole home, or goes on with a clean that was paused |
| Fan off | Stops and returns to the dock |
| Fan speed | Suction. The slider moves to the nearest strength the robot has |
| Battery | The charge, whether it is charging, and a low battery warning below 20% |

- **The fan is on while the robot cleans**, also while it washes the mop or charges in the middle of a clean. It is off while the robot is paused, stuck, or on its way home after a clean.
- **Pausing** isn't possible from Apple Home: off always sends the robot home. After a pause made elsewhere, turning the fan on goes on with the same clean.
- **Changing the speed alone never starts the robot.** It sets the suction for the next clean. A speed of 0 is the same as off.
- **Mopping only, smart mode and settings for each room have no strength.** The slider then keeps the last one. Moving it leaves that mode and sets the strength you chose; turning the fan on without moving it leaves the mode as it is.
- Turning the fan off while the robot is already on its dock and not in the middle of a clean does nothing. Emptying, washing and drying go on.
- A tile follows your tap at once. If the robot doesn't do what was asked, the tile goes back after up to 20 seconds, or as soon as the robot refuses.
- **No Response** means the robot answers neither on the home network nor through the cloud. After the bridge restarts it has 30 seconds to be found before Apple Home says so.

The accessory's details show Roborock as the manufacturer, the model, the serial number (the robot's ID in the Roborock account when it gives none) and the robot's firmware. HomeKit takes only numbers there, so `02.16.12` appears as `2.16.12`. A robot that gives no version shows the bridge's.

## What you can add

Choose these on the robot's page, under **In Apple Home**. Only what the robot and its dock can do is offered. A new robot starts with a switch for each routine, Return to dock, Cleaning finished and Error or stuck. One added with version 0.4.0 or earlier started without the routines; turn them on there if you want them.

| Choice | In Apple Home | What it does |
|---|---|---|
| A switch for each room | A fan per room, with the room's name | [Cleans that room](#rooms) |
| A switch for each routine | A switch per routine of the Roborock app | Runs the routine, then goes off again after a second. Routines run through the cloud, so they need the internet and a valid sign-in |
| Return to dock | Switch | Sends the robot home, then goes off again. It also cancels rooms just switched on |
| Find the robot | Switch | The robot makes a sound; the switch goes off again |
| Empty the dustbin | Switch | On while the dock empties the dustbin, whoever started it. Off stops it |
| Wash the mop | Switch | On while the dock washes the mop. Off stops it |
| Dry the mop | Switch | On while the dock dries the mop. Off stops it |
| Cleaning | Occupancy sensor | Detects occupancy while the robot cleans, like the fan |
| On the dock | Occupancy sensor | Detects occupancy while the robot is on its dock, also in the middle of a clean |
| Cleaning finished | Motion sensor | Detects motion for one minute after a clean has ended well. A clean that was stopped or ended in an error doesn't count |
| Error or stuck | Contact sensor | Open while the robot reports an error, closed otherwise |
| Filter | Filter maintenance | The filter's remaining life in percent, and that it is due for a change at 5% or less |

The sensors are there for automations: a notification when "Cleaning Finished" detects motion, for example, or a light when "Error or Stuck" opens. Apple Home sends notifications for contact, motion and occupancy sensors once they are turned on in the accessory's settings.

Every item is one more thing in the accessory. A home with many rooms and routines gets crowded, so start with what you use. To have each item as a tile of its own, open the accessory's settings in Apple Home and choose **Show as Separate Tiles**.

## Rooms

- **Rooms switched on within 3 seconds of each other are one clean**, in the order they were switched on. Each further room starts the 3 seconds again. A scene that turns on several rooms works the same way.
- They stay on until that clean ends, also while it is paused.
- **A room switched on later starts a new clean** with that room only: the robot can't add a room to a clean under way. The rooms of the earlier one go off.
- **Switching a room off** before the robot was told takes it out. Afterwards the robot can't leave out one room: the tile goes off, and the robot still cleans that room with the others. Switching off the last one sends the robot home.
- Rooms are cleaned with the suction, water and passes set on the robot.
- A single room started from the bridge's page or over MQTT shows as on too. For cleans started in the Roborock app, by a schedule or by a routine the bridge isn't told which rooms they cover, so only the robot's fan is on.
- The rooms are those of the map in use, with their names from the Roborock app. In a home with several floors they change with the map: rooms of the other floor leave Apple Home, and automations that use them have to be set up again.

## Names

The robot has the name it has on the bridge; rooms and routines have their names from the Roborock app. Everything else is named in English: Return to Dock, Find Robot, Empty Dustbin, Wash Mop, Dry Mop, Cleaning, On the Dock, Cleaning Finished, Error or Stuck, Filter.

Any of these can be renamed in Apple Home. The bridge remembers those names, also after a restart and in a settings backup. A name given in Apple Home stays when the room or routine is renamed in the Roborock app later.

## When something changes

Adding or removing a robot, a new name, other choices, and new rooms or routines reach Apple Home by themselves within seconds. No restart and no new pairing are needed. Apple Home can hold on to the name it first got for something; if it does, rename it there.

- What stays keeps its place: Apple Home keeps the room, the name and the automations of every item that is still there.
- What goes is forgotten: its automations have to be set up again if it comes back.
- A robot that is removed from the bridge and added again is a new accessory.

## What HomeKit can't show

- **A robot vacuum.** Siri knows the robot as a fan: "Turn on Dusty" works, "Vacuum the kitchen" doesn't. "Turn on Kitchen" does, once the rooms are added. With Matter the robot is a real robot vacuum in Apple Home, but one bridge shows only one robot there.
- The map, live video, and cleaning a zone or going to a point.
- Pause, stop, and the choice between vacuuming and mopping. A routine from the Roborock app can do the latter: it appears as a switch.
- What kind of error it is. The bridge's page says so, and what to do about it.
- Water tanks, the dust bag and the other parts that wear out.

All of these are on the bridge's page.

## Pairing

1. Choose HomeKit during setup. The bridge shows a QR code and an eight-digit code.
2. In Apple Home, choose **Add Accessory** and scan the code. The iPhone has to be on the same home network as the bridge.
3. Apple Home says that the accessory is not certified, because the bridge has not been through Apple's certification. Choose **Add Anyway**.
4. Pick a room for the bridge and for each robot. **Identify** makes that robot say where it is.

- **Pairing is open for 10 minutes** after the bridge starts, as HomeKit asks for. Showing the pairing code again in the bridge's settings opens it for another 10 minutes.
- The code belongs to this bridge. It is made at random when it is first needed and stays the same when the settings are erased.
- Everyone in the home shares one pairing. Invite people in Apple Home, not by pairing again.
- Controlling the robots away from home, and automations, need a home hub: an Apple TV or a HomePod.

A new address, a new Wi-Fi password, renaming, and updates of the bridge or the robot don't need a new pairing.

## Resetting

- **The bridge is gone from Apple Home but can't be added again**, or the other way round: remove its pairings in the bridge's settings. The bridge forgets every controller and restarts, and can then be added like a new one. If it is still in Apple Home, remove it there first.
- **Removing the bridge in Apple Home** ends the pairing too, as long as the bridge can be reached at that moment.
- Erasing all settings ends the pairing as well, along with everything else.

With a new pairing Apple Home starts afresh: rooms and automations have to be set up again.

## For developers

The code is in [`components/chb_homekit`](../components/chb_homekit/README.md). It is built on Espressif's `esp-homekit-sdk` (HAP over IP). The bridge is a HAP bridge with one bridged accessory for each robot. The HAP server listens on port 51827, because port 80 belongs to the web page.

| Service | Characteristics, in this order |
|---|---|
| `Fanv2`, primary: the robot | `Active`, `CurrentFanState`, `Name`, `RotationSpeed` |
| `Battery` | `BatteryLevel`, `ChargingState`, `StatusLowBattery`, `Name` |
| `Fanv2`: a room | `Active`, `CurrentFanState`, `Name`, `ConfiguredName` |
| `Switch` | `On`, `Name`, `ConfiguredName` |
| `OccupancySensor`, `MotionSensor`, `ContactSensor` | the state, `Name`, `ConfiguredName` |
| `FilterMaintenance` | `FilterChangeIndication`, `FilterLifeLevel`, `Name`, `ConfiguredName` |

All of them are linked to the robot's fan. `CurrentFanState` is blowing while the robot cleans, and idle while it is active but doing something else, such as washing the mop.

**Accessory IDs** come from the robot's settings and are never used again. **Instance IDs** are fixed for each service, because Apple Home keeps automations and scenes by them. A characteristic has the number of its service plus its place in the table above, counted from 1.

| Service | Instance ID |
|---|---|
| The robot's fan, its battery | 16, 32 |
| A choice | 48 + 16 × its place in `CHB_SHOWS` (`chb_core.h`), counted from 0 |
| A room | 1024 + 8 × the number the robot knows it by |
| A routine | 100000 + 8 × the last five digits of its ID. Should two of a robot's routines share those, the one with the higher ID takes the next free place |

So a new choice, room or routine moves none of the others. Services are listed in the order of `CHB_SHOWS`, rooms by number and routines by ID. New entries of `CHB_SHOWS` go at its end, and new characteristics at the end of their service.

**The configuration number**, which tells controllers to read the accessories again, grows once for each set of changes. The bridge keeps a hash of what the accessories are made of (the `hk_db` system record), so changes made while HomeKit wasn't running count too.

**Limits**: HomeKit allows 150 accessories on a bridge and 100 services in an accessory. Six robots make 7 accessories, and a robot with 32 rooms, 24 routines and every choice has 69 services.
