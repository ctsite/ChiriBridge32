# chb_matter

One robot as a Matter robot vacuum, built on `esp-matter` and commissioned over the network only (no Bluetooth). The node has two endpoints: the root, and the robot itself with its run mode, clean mode, operational state, rooms and battery. There is no Matter bridge in between, because Apple Home wants every robot vacuum to be a device of its own.

Starts only when the platform setting is Matter, and only once the bridge has a robot. Built only into images with Matter: the root `CMakeLists.txt` leaves it out of the others.

| File | What it does |
|---|---|
| `src/chb_matter.cpp` | The node: setup code (made on first start and kept in the `fctry` partition), what the node says about itself, starting, pairing and unpairing |
| `src/mt_vac.cpp` | The robot's endpoint: commands of controllers to `chb_core`, and the robot's news to controllers |
| `src/mt_map.c` | A robot's state, errors and battery in Matter's numbers, and what a start leads to. Plain C without the SDK, tested on the host by `test/host/test_mt_map.c` |
| `chip_project_config.h` | Settings of the Matter SDK itself |

Depends on: `chb_core`, `chb_base`, `chb_net`, `chb_settings`.

Spec: [matter.md](../../docs/matter.md)
