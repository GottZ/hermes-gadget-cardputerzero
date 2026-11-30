# Hermes Gadget 0.1.0

First release for the M5Stack CardputerZero.

- Hold a key, ask your own Hermes Agent, and hear and read the reply.
- Confirmation questions and cards from the agent on the 320×170 screen.
- Camera snapshots on request, and the IMU and infrared transmitter offered to
  the agent as tools.
- Set-up at the device with the keyboard on first start: type your agent's
  address, test the connection, pair. The settings live in
  `~/.config/hermes-gadget-cz/config.json`.
- Needs a Hermes Agent with the Hermes Gadget plugin, reachable over the
  network; voice needs speech recognition and text-to-speech on the agent.

Built on the Hermes Gadget SDK by Adolanium (https://github.com/Adolanium/hermes-gadget-sdk, MIT license): this app runs the SDK's device core unchanged on the CardputerZero.

Hermes Gadget is an independent, community-made project. It is not affiliated
with, endorsed by, sponsored by or supported by Nous Research.
