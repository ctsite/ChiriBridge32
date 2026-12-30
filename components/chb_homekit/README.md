# chb_homekit

HAP bridge built on `esp-homekit-sdk`: one bridged accessory per robot. HomeKit has no robot vacuum, so the accessory is a `Fanv2` (on cleans, off sends home, the speed is the suction) and a battery, with what the person chose of `CHB_SHOW_*` linked to it: a fan for each room, a switch for each routine and for the dock's work, sensors, and the filter's life. Makes the setup code and setup ID on first use and keeps them in the `fctry` partition. Starts only when the platform setting is HomeKit, and listens on port 51827, not 80.

- `src/hk_robot.c`, plain C without HAP or FreeRTOS: which services a robot has, their instance IDs and names, and the state between a tap in the Home app and the robot that follows (rooms collected into one clean, values held until the robot agrees). Times are passed in, so it can be tested on the host.
- `src/chb_homekit.c`: the setup code, building the accessories, HAP's callbacks, and the task that brings accessories and values up to date.

Things to know before changing it:

- Instance IDs are permanent (`hk_robot.h`): Apple Home keeps automations by them. Raise `LAYOUT` when the same choices give other services or characteristics.
- HAP's callbacks don't wait for a robot. They use only functions of `chb_core` that return at once; the rest happens in the task `chb_hap`.
- An accessory that changes is built anew under the same ID, and the old one is kept for 10 seconds, because HAP's server may still be sending from it.
- The SDK's allocations are sent to PSRAM by the linker (`--wrap` in `CMakeLists.txt`): a robot with many rooms and routines has hundreds of characteristics.
- HAP's queue drops events that don't fit, so values go out eight at a time.
- Names given in the Home app are kept in the settings document `hk_names`, by accessory and instance ID.

Depends on: `chb_base`, `chb_core`, `chb_net`, `chb_ota`, `chb_settings`.

For users, and the services in detail: [homekit.md](../../docs/homekit.md)
