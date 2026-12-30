# MQTT

MQTT is optional and runs alongside HomeKit or Matter, or with both of them off. It publishes what each robot is doing and takes commands, with Tasmota's topic layout, so existing tools and habits carry over. With Home Assistant, the robots appear by themselves ([below](#home-assistant)). The settings are on the MQTT tab.

## Topic names

The bridge has a device topic, `<topic>`, and each robot is a level below it, `<topic>/<robot>`. The device topic is the "Device name" on the MQTT tab: 1 to 32 ASCII letters, digits, `_` or `-`. Left empty it is `chiri_<XXXX>`, where `XXXX` is the bridge ID, the same as in the hotspot's name. Only a name set by hand is stored, so a backup restored on another bridge takes that bridge's ID. Bridges sharing a broker need different names: the name is also the client ID, so two bridges with one name would take turns disconnecting each other.

With the device topic `chiri_7F3A`:

| Topic | Direction | Payload |
|---|---|---|
| `cmnd/<topic>/<robot>/<Command>` | to bridge | a [command](#commands), for example `cmnd/chiri_7F3A/upstairs/Action` with `start` |
| `cmnd/<topic>/Routine` | to bridge | runs a routine, whichever robots it is for |
| `stat/<topic>/<robot>/RESULT` | from bridge | JSON result of each command; `stat/<topic>/RESULT` for the bridge's own |
| `tele/<topic>/<robot>/STATE` | from bridge, retained | [JSON state](#state), after each change and every telemetry interval (default 60 s, 10 to 3600 s) |
| `tele/<topic>/<robot>/HASTATE` | from bridge, retained | the state as Home Assistant's vacuum entity reads it, while discovery is on |
| `tele/<topic>/<robot>/LWT` | from bridge, retained | `Online` or `Offline`: whether the **robot** answers |
| `tele/<topic>/STATE` | from bridge | the bridge's own state, every telemetry interval: `UptimeSec`, `Heap`, `RSSI`, `Robots` |
| `tele/<topic>/LWT` | from bridge, retained | `Online` or `Offline`: the **bridge** (MQTT last will) |
| `homeassistant/<component>/<topic>/…/config` | from bridge, retained | [Home Assistant discovery](#home-assistant), when it is on |

- Retained topics are published with QoS 1, the others with QoS 0.
- **Retained commands are ignored.** The copy a broker keeps would come again at every connection and start a robot long after it was meant.
- A robot's `LWT` is published when the bridge connects and at once when it changes. A robot counts as offline when it answers neither on the home network nor through the cloud.

**A robot's topic part** is ASCII and fixed when the robot is added. It is made from the robot's name: the ASCII letters and digits, lowercased, with everything between them turned into one `_`, cut off at about 24 characters. `Living Room` gives `living_room`. When that leaves fewer than 3 letters and digits, as with most names in Chinese or Japanese, it is `robot_` and the last 6 characters of the robot's ID. When another robot already has it, `_2`, `_3` and so on is added. Renaming a robot never changes it, because automations depend on it.

## Commands

| Command | Payload | For |
|---|---|---|
| `Action` | `start` (the whole home, or go on after a pause), `pause`, `resume` (only what was paused), `stop`, `dock`, `locate` (it makes a sound), `spot` (cleans around where it stands) | every robot |
| `Action` | `dust`, `dust_stop` (empty the dustbin), `wash`, `wash_stop` (wash the mop), `dry`, `dry_stop` (dry it) | robots whose dock does that |
| `Mode` | `vacuum`, `vacuum_mop`, `mop`, `custom` (each room's own settings), `smart` | the modes the robot has |
| `Fan` | `quiet`, `balanced`, `turbo`, `max`, `max_plus`, and `gentle`, or `off` where the robot can mop alone | the strengths the robot has |
| `Water` | `off`, `low`, `medium`, `high`, `extreme`; `off` and `1` to `30` on robots that set it in 30 steps | robots that set the water |
| `Route` | `fast`, `standard`, `deep`, `deep_plus` | robots that choose a mopping route |
| `CleanRooms` | [rooms](#rooms) by number or name | robots that clean chosen rooms |
| `Routine` | a routine of the Roborock app, by ID or name; also on the bridge's own topic | the robot's routines |
| `Rpc` | [anything else the robot understands](#rpc) | every robot |

Command names and the names in payloads may be written in any case. For `Fan`, `Water` and `Route` the robot's own code works too, for example `103` for `turbo`.

**An empty payload** never does anything. It publishes the robot's `STATE` again; with `CleanRooms` or `Routine` it lists what there is to choose from: `{"Rooms": {"16": "Kitchen", "17": "Living room"}}`, `{"Routines": {"1234567": "Before dinner"}}`.

Every other command is answered on `stat/<topic>/<robot>/RESULT`:

- **Accepted:** `{"<Command>": "<payload>"}`, for example `{"Fan": "turbo"}`. The robot was told; the next `STATE` shows what it did.
- **Refused:** `{"Command": "Error", "Error": "<code>", "Input": "<Command>"}`, where the code is:

| Code | Meaning |
|---|---|
| `bad_value` | the payload can't be read, or the robot doesn't have that mode, strength, water or route |
| `unknown_command` | there is no such command |
| `unknown_room`, `unknown_routine` | the robot has no room or routine of that number or name; nothing was started |
| `offline` | the robot doesn't answer; the command isn't kept for later |
| `unsupported` | the robot or its dock can't do that, or not now, such as `resume` with nothing paused |
| `failed` | it couldn't be sent. For a routine: the bridge isn't signed in to the Roborock account |
| `refused` | the robot said no |
| `too_long` | the payload is longer than 1024 bytes |
| `busy`, `no_memory` | too much at once; try again |

A robot can also refuse something a moment after it was accepted. Then a second `RESULT` follows with `refused`, and `Input` names what was refused as the bridge calls it: an action such as `start`, `mode`, `codes` (fan, water or route), `clean_rooms`, or `scene` (a routine, on the bridge's topic). It comes for commands from the web page or a home app as well.

Commands to a topic that is none of this bridge's robots are ignored.

### Rooms

`CleanRooms` cleans rooms in the order given:

```
16,17
Kitchen, Living room
["Kitchen", 17]
{"rooms": ["Kitchen", 17], "repeat": 2}
```

`repeat` is 1 to 3. Without it the robot uses its own setting. A room whose name has a comma is best put in the JSON form. The numbers and names are those of the map in use, so they change with the floor. If one of the rooms isn't there, none is cleaned.

### Rpc

`Rpc` passes a request on as it is and publishes what the robot says. The payload is a method, or a method with its parameters:

```
get_consumable
{"method": "set_custom_mode", "params": [102]}
```

The result is `{"Rpc": "<method>", "Result": …}`, or `{"Command": "Error", "Error": "<code>", "Input": "Rpc", "Method": "<method>"}` with what the robot said in `Result` when it said something. The codes are `refused`, `unknown` (the robot doesn't know the method), `timeout`, `offline`, `blocked`, `no_robot`, `no_memory`, `bad_value` and `busy`. Requests run one after the other, up to four can wait, and one that gets no answer takes up to 20 s.

Methods that delete maps, reset the robot, or touch its Wi-Fi or passwords are `blocked`: the bridge never passes them on. Everything else goes through, so whoever may publish to the broker can change any setting of the robot.

## STATE

`tele/<topic>/<robot>/STATE` holds only what the robot has and the bridge knows:

```json
{"Phase": "cleaning", "Battery": 84, "Mode": "vacuum_mop", "Fan": "balanced", "Water": "medium",
 "Route": "standard", "Error": 0, "ErrorName": "none", "DockError": 0, "DockErrorName": "none",
 "Area": 12.3, "Time": 1230, "Progress": 40, "Room": 17, "RoomName": "Living room", "Map": 0,
 "MopAttached": true, "Parts": {"main_brush": 87, "side_brush": 71, "filter": 54, "sensors": 12},
 "Tanks": {"clean_water": "ok", "dirty_water": "check"}, "Online": true, "Local": true}
```

| Field | Meaning |
|---|---|
| `Phase` | `offline`, `idle`, `cleaning`, `paused`, `returning`, `charging`, `charged`, `emptying`, `washing`, `drying`, `mapping`, `going` (to a point on the map), `driven` (by remote control), `busy` (anything else, such as an update), `error` |
| `Battery` | percent |
| `Mode`, `Fan`, `Water`, `Route` | as in the [commands](#commands). In the modes `custom` and `smart` the other three are `custom` or `smart` too. A code without a name is its number, as text |
| `Error`, `ErrorName` | the robot's error number, and a name that stays the same: `main_brush_jammed`, `robot_trapped`, `no_dustbin` … `none` for 0, `error_<number>` for one the bridge doesn't know |
| `DockError`, `DockErrorName` | the same for the dock: `clean_water_empty`, `dirty_water_full`, `duct_blocked` … |
| `Area`, `Time` | m² and seconds of this clean, or of the last one |
| `Progress` | percent, on robots that report it |
| `Room`, `RoomName` | the room it is cleaning, when that is known, such as while it cleans a single one |
| `Map` | the number of the map in use, from 0 |
| `Parts` | percent of its life left for each part the robot counts: `main_brush`, `side_brush`, `filter`, `sensors` (until they want cleaning), `strainer`, `dock_brush`, `roller`. How full the dust bag is, no robot measures: see `Tanks` |
| `Tanks` | `ok`, or `check` when it is missing, empty or full: `clean_water`, `dirty_water`, `dust_bag`, `fluid` |
| `Online` | whether the robot answers. While it doesn't, the rest is what it said last |
| `Local` | whether the last answer came over the home network rather than through the cloud |

It is published once the robot has answered since the bridge started; until then the broker has the one from before.

## Home Assistant

With discovery on (the default), every robot becomes a device in Home Assistant, below a device for the bridge. Nothing has to be set up there but the MQTT integration, with its usual discovery prefix `homeassistant`.

| Entity | What | On |
|---|---|---|
| `vacuum` | start, pause, stop, return to dock, locate, clean spot, fan speed, cleaning areas, `send_command` | every robot |
| `sensor` | status, battery, cleaned area, cleaning time, error | every robot |
| | cleaning progress | robots that report it |
| | dock error | docks that empty the dustbin or wash the mop |
| | what is left of each part, in percent | the parts the robot counts |
| `binary_sensor` | charging, problem | every robot |
| | mop attached | robots that set the water |
| | clean water tank, dirty water tank, dust bag, cleaning fluid: on when one wants a look | what the dock reports |
| `select` | cleaning mode, water flow, mop route | what the robot can choose |
| `button` | empty dustbin, wash mop, dry mop | what the dock can do |
| | each routine of the Roborock app the robot takes part in | |

- **The vacuum entity's state** is one of Home Assistant's six. Emptying, washing, drying and charging are `docked`; mapping, going to a point and being driven are `cleaning`; `busy` is `idle`. The status sensor has all of them.
- **The battery is a sensor**, because Home Assistant's vacuum entity no longer has one.
- **Cleaning areas** needs Home Assistant 2026.5 or later. Its vacuum settings ask once which room belongs to which area. When the rooms change, also by taking the robot to another floor, Home Assistant may ask again.
- **`vacuum.send_command`** goes to `Rpc`. A command without parameters is the method alone. A list of parameters needs the key `params`, because Home Assistant drops a bare list:

  ```yaml
  action: vacuum.send_command
  target:
    entity_id: vacuum.upstairs
  data:
    command: set_custom_mode
    params:
      params: [102]
  ```

- **In the modes `custom` and `smart`** the water and route selects show unknown: each room, or the robot, has its own.
- **Availability.** A robot's entities are available only while both its own `LWT` and the bridge's say `Online`.
- **Names and IDs.** Unique IDs are `chiribridge32_<XXXX>_<robot>` and the entity's suffix. They don't contain the device topic, so they stay the same under a new device name.
- **What changes later.** A new name, new firmware, another dock, a part or a tank that reports for the first time, and new or removed routines publish the configs again. A reading that goes missing removes nothing.
- **Turning discovery off** clears the configs, so the entities disappear.

## What stays on the broker

When a robot is removed, the bridge clears its retained topics and its entities. It keeps the list of what it published in memory, so a robot removed while MQTT was off, or a routine deleted while the bridge was restarting, leaves its topics on the broker. A robot removed while the broker was away is cleared when the connection is back.

Changing the device name while connected clears everything under the old name first. Changed while MQTT is off or disconnected, the old topics stay. Any MQTT tool can remove them, by publishing an empty retained message to each.

## Connection

- Broker host, port (1883, or 8883 with TLS), and a username and password if the broker wants them. The client ID is the device topic, with a keep-alive of 60 s.
- With TLS, the broker's certificate is checked against the usual public certificate authorities, and this can't be switched off. A broker with a self-signed certificate needs a custom build whose options name its CA certificate (`CHB_MQTT_CA_FILE` in `config/user_config.h`).
- A TLS connection keeps one of the bridge's four TLS sessions for as long as MQTT is on. When none is free within 10 s, the state is `error` with the code `tls`, and the bridge tries again every 30 s.
- The password can be set but not read back: the settings page never receives it.
- After a lost or failed connection the bridge tries again every 10 s. The state shown is `connecting`, `connected`, or `error` with a code: `unreachable`, `dns`, `tls`, `auth`, `refused` or `no_memory`.
- Build options can turn MQTT on with a broker for a new bridge (`CHB_MQTT_*` in `config/user_config.h`), including another prefix than `chiri`. They apply only while the bridge has no MQTT settings.
