# chb_core

The robots, and the only owner of their state. It holds:

- the Roborock account: signing in, its homes and robots, the robots' keys (`chb_core_account.c`);
- the robots chosen for the bridge, up to `CHB_VACS_MAX`, with their names, what each shows in Apple Home and their last known state;
- one task for all of them that looks after each robot's connection (home network first, the cloud when that fails), asks for the state, and reads maps only while somebody looks at them;
- commands: what "start" or "dock" means in the state a robot is in, one queue per robot, and the check that a robot can do it (`chb_core_cmd.c`);
- schedules, in the robot or in the cloud, whichever it uses (`chb_core_sched.c`);
- events for everyone else: a new state, a new map, a refusal;
- the platform registry (`chb_platform.h`), through which the web UI reaches HomeKit or Matter.

HomeKit, Matter, MQTT and the web UI talk only to this component, never to `chb_rr`'s connections.

Depends on: `chb_rr`, `chb_settings`, `chb_base`.

More: [architecture.md](../../docs/architecture.md#robots)
