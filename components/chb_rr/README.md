# chb_rr

The Roborock protocol, version 1.0. Nothing here knows about settings, homes or web pages.

- `rr_proto.h`: the frames, their encryption and checksums, over the cloud's MQTT and the home network's TCP; plain C.
- `rr_model.h`: what the codes mean: states, errors, suction, water and routes, and what each model can do; the commands the bridge never passes on; plain C.
- `rr_sched.h`: both kinds of schedules as one; plain C.
- `rr_link.h`: the connections to a robot and to the cloud's MQTT server, and requests with their answers.
- `rr_cloud.h`: the account's side: signing in, homes, robots, routines and jobs.

The plain C parts are tested on the computer (`test/host/test_rr_*.c`).

More: [roborock-protocol.md](../../docs/roborock-protocol.md)
