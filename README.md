# esphome-comfortnet [![Made for ESPHome](https://img.shields.io/badge/Made_for-ESPHome-black?logo=esphome)](https://esphome.io)

This [ESPHome](https://esphome.io) package enables local control of a ComfortNet compatible appliance, such as Daikin, Goodman and Amana HVAC, and creates entities in Home Assistant to control and monitor these devices. This package provides more detailed and reliable sensors than Daikin's (or other manufacturer's) cloud-based [DaikinSkyport](https://github.com/apetrycki/daikinskyport) available in HACS, and does so without any requirement for internet access by accessing the device either via its RJ11 diagnostics port, or via the 1/2/R/C thermostat connection, depending on device model.

This package and the DaikinSkyport integration can coexist if desired.

As this is heavily inspired by [ESPHome-Econet](https://github.com/esphome-econet/esphome-econet), much of the setup is the same, however Econet will need to be swapped with ComfortNet.

## Protocol Resources

[ComfortNet-HVAC-ESP32](https://github.com/smurf12345/home-assistant/tree/main/ComfortNet-HVAC-ESP32) debug script provided the initial start and proof of concept.
[Net485](https://github.com/kpishere/Net485) was an invaluable resource in getting an idea of a real implementation of the ClimateTalk protocol.
Thank you to [rrmayer's ClimateTalk documentation](https://github.com/rrmayer/climate-talk-web-api/tree/master/docs/spec) for being maybe the last place on the internet where old Climate Talk documentation is available.

## Supported Daikin Hardware

Theoretically, modern Daikin, Goodman and Amana HVAC Systems should work (and potentially other major brands that use a variant of ClimateTalk 2.0), however this is only tested on Daikin One+ so far.

## Required ESPHome Hardware

All that's needed to run ESPHome-ComfortNet is an ESP32 or ESP8266 microcontroller, an RS485 interface, either a phone cord or some wires and ingenuity to hook it up to your ComfortNet appliance and a USB-C charger to power it. For simplicity, we recommend the M5Stack K045 Kit, which includes both the ESP32 & RS485 components in a simple package.

Be warned that certain HVAC board models (like the Emerson PCBKF105) don't seem to have fully wired debug ports, and may require wiring straight to the thermostat lines, either by splicing them, or hooking into the connections (such as wirenuts) inside the HVAC.

ComfortNet is traditionally wired between equipment with Data 1, Data 2, R (24V AC), C (ground). In RS485 terms, Data 1 = A and Data 2 = B. PLEASE NOTE that power is supplied as 24V AC, NOT direct current, and is thus incompatible with most ESP hardware. You will need another way to power it, or a device that can take AC input. A 24VAC to 12VDC transformer may be an option.

Finally, ground is not strictly required for RS485, as it uses the differential pair to communicate rather than relative to ground, however it's often suggested to connect ground anyways for a variety of reasons.

For full details on what hardware to buy, head over to the [ESPHome-Econet Recommended Hardware Purchase and Setup on their wiki](https://github.com/esphome-econet/esphome-econet/wiki/Recommended-Hardware-Purchase-and-Setup-Instructions).

<img src="https://github.com/esphome-econet/econet-docs/blob/main/photos-and-screenshots/Correctly-Wired-K045.jpeg?raw=true" alt="A correctly wired K045 unit." width=25%>

## Diagnostic Port Wiring

Diagnostic RJ-11 plug, front view. Only 1/2 (A/B) are strictly necessary, however R/GND is also recommended.

```
             ┌─────────┐
          1 ─┼──       │
C (24VAC) 2 ─┼──       └──┐
2     (B) 3 ─┼──          │
1     (A) 4 ─┼──          │
R   (GND) 5 ─┼──       ┌──┘
          6 ─┼──       │
             └─────────┘
```

As defined in ClimateTalk Alliance CT2.0 CT-485 Physical Specification, Revision 01\
5.4.3 Diagnostic Mating Plug\
Figure 9 - Four-Pin RJ-11 Pin Assignment

As defined in 7.2 Transmission Bus Stability, it is generally recommended to connect the ground line between devices, however a 100Ω resistor to the ground connection may be desired for very long cable runs to an externally powered device, to prevent ground loops. More details are present in the documentation if needed.

## Device Framework

This has been built primarily with ESP-IDF in mind, however it will also run on the Arduino framework, albeit with some downsides. Persistent MAC addresses are not implemented at the moment, nor are they configurable, so the Arduino framework will randomly generate a new MAC at each restart. Additionally, random number generation on modern ESP32 chips should be significantly more random than Arduino PRNG.

## Software Installation

ESPHome-ComfortNet requires ESPHome 2026.11.0 or newer.

For alternative software installation methods and details on how to customize your configuration, check out [the ESPHome-Econet detailed Software Configuration and Installation Guide on their wiki](https://github.com/esphome-econet/esphome-econet/wiki/Initial-ESPHome%E2%80%90econet-Software-Configuration-and-Installation). Please make sure to replace any references to ESPHome-Econet with ESPHome-ComfortNet though!

## ClimateTalk command services

The base package registers the following Home Assistant API services. These are low-level ClimateTalk commands; only call them for equipment that supports the requested function. Setpoints are integer Fahrenheit values. System mode values are `0` = off, `1` = cool, `2` = auto, `3` = heat, and `4` = backup heat. Thermostat fan-key state is `0` = auto or `1` = manual; `demand` is the one-byte value required by the protocol for manual selection.

| Service | Arguments | Purpose |
| --- | --- | --- |
| [`thermostat_set_heat_setpoint`](comfortnet_base.yaml:40) | `temperature_f` | Set thermostat heat setpoint (40–100 °F). |
| [`thermostat_set_cool_setpoint`](comfortnet_base.yaml:45) | `temperature_f` | Set thermostat cool setpoint (40–100 °F). |
| [`thermostat_set_system_mode`](comfortnet_base.yaml:50) | `mode` | Change thermostat operating mode. |
| [`thermostat_set_fan_key`](comfortnet_base.yaml:55) | `state`, `demand` | Select automatic or manual thermostat fan operation. |
| [`thermostat_set_hold_override`](comfortnet_base.yaml:61) | `enabled` | Enable or disable thermostat hold override. |
| [`furnace_set_heat_demand`](comfortnet_base.yaml:66) | `demand_percent`, `duration_minutes` | Issue furnace heat demand. |
| [`furnace_set_cool_demand`](comfortnet_base.yaml:74) | `demand_percent`, `duration_minutes` | Issue furnace cool demand. |
| [`furnace_set_backup_heat_demand`](comfortnet_base.yaml:82) | `demand_percent`, `duration_minutes` | Issue backup-heat demand. |
| [`furnace_set_defrost_heat_demand`](comfortnet_base.yaml:90) | `demand_percent`, `duration_minutes` | Issue defrost-heat demand. |
| [`furnace_set_aux_heat_demand`](comfortnet_base.yaml:98) | `demand_percent`, `duration_minutes` | Issue auxiliary-heat demand. |
| [`furnace_set_fan_demand`](comfortnet_base.yaml:106) | `mode`, `demand_percent`, `duration_minutes` | Issue timed furnace fan demand. |

Demand commands accept 0–100 percent and a 1–15 minute refresh duration. Fan-demand modes are `0` = manual, `1` = cooling, `2` = heating, `3` = auxiliary heat, `4` = emergency heat, and `5` = defrost. Demand commands are temporary requests to the equipment, not substitutes for the thermostat's normal mode/setpoint controls; the equipment may reject unsupported requests.

The `ComfortNet Queued Messages` diagnostic sensor reports the pending request queue depth. It includes a request that has been transmitted but is still awaiting its protocol response; it does not include scheduled polls that have not yet entered the pending queue.

## Shadow room requests

The [Home Assistant example](homeassistant.yaml) instantiates the [room package](packages/room_shadow.yaml)
four times. Each instance has a unique `room_id` and `room_name`. Set `room_entity` to a numeric Home
Assistant temperature entity whose delivered value is in **°F**. Optional include variables are:

| Variable | Default | Meaning |
| --- | --- | --- |
| `room_offset_f` | `0.0` | Signed °F difference added to the central target. Positive means a warmer room target in either mode. |
| `room_deadband_f` | `1.0` | Nonnegative °F difference on either side of the room target. The default matches the initial legacy deadband but does not follow live changes to that control. |
| `room_delivery_timeout_ms` | `900000` | Positive delivery timeout in milliseconds (15 minutes by default). |

Each room's existing raw import still feeds legacy arbitration unchanged. The read-only Shadow Request
and Shadow Status entities update on the 15-second supervisor pass, after legacy decisions and commands.
Compare the `room_shadow` log lines with the preceding `hvac_supervisor` line, which shows the legacy
room winner and final command percentages. Shadow Request is a hypothetical, hallway-gated room
contribution in the current central heating or cooling direction (20 percentage points per °F beyond
the deadband, truncated and capped at 100%). It is **not** a final command: it does not model the
post-arbitration limits, request fan circulation, or move dampers. There is no live-enable control.

Freshness is measured from the last finite delivery to that room on the ESPHome monotonic clock.
Home Assistant may replay a cached value on reconnect: that counts as a delivery, not proof of
measurement age. Even an unchanged reading expires if no updates are delivered before the timeout.
A missing, invalid or expired delivery yields zero shadow request. ESPHome API connectivity may include
clients other than Home Assistant, so a connection alone never qualifies a room. Any observed API client
disconnect clears all shadow samples conservatively, including when another client stays connected.
Reconnect alone cannot restore them; each room needs its own new valid delivery. If an outage is not yet
visible to the API server, the delivery timeout still applies.

### Damper commissioning prerequisite

The damper switches are software placeholders only, with no wiring or hardware verification. Keep them
unwired until a qualified HVAC professional verifies that the actual actuators fail open on loss of power
or control. Before authorizing any closures, qualified HVAC commissioning must verify minimum equipment
airflow and total external static pressure against manufacturer limits at the worst authorized damper
combination and across the applicable operating stages. One open room or an unverified CFM reading
alone does not establish airflow safety.

## Contributing to ESPHome ComfortNet

Contributions to the ESPHome-comfortnet are welcome and encouraged! If you're looking to help out and need inspiration, please check out [the list of open issues](https://github.com/esphome-comfortnet/esphome-comfortnet/issues).

## Supply heat protection and autotune verification

The Home Assistant thermostat supervisor uses the local Dallas **supply** probe
for its heat limit; the separate Dallas **return** probe still serves the
hallway/return agreement check. On boot there is no usable supply reading. A
nonfinite delivery invalidates the reading even if the preceding one was good;
35 seconds without a delivery makes it stale (15-second polls, one missed
update plus 5 seconds of margin). This takes effect on the next 15-second
supervisor pass. A fresh finite delivery can recover heat subject to every
other limit. A nonfinite ceiling also blocks heat. Valid readings still derate
linearly in the final 3 °C below the ceiling and block heat at or above it.
Look for `supply_guard=` in `hvac_supervisor` and before/after percentages in
`safety_limit` when the guard acts on a nonzero heat request.

This is a supervisor request limit, not a board-level interlock or instant
shutdown. The supervisor still requests fan, optional Dry, heat, and cool in
that order, with the existing two-minute leases. In primary mode a zero heat
request replaces the cached demand; later transmission depends on bus state,
queue depth, and inactive-channel rules (primary mode may omit heat=0 when
cooling is active). In non-primary mode a valid zero can enter the pending
queue when joined. Neither result proves what the board received or did, and
earlier demand may still be effective. Reported airflow and climate action are
not command acknowledgments. The existing low-level manual ComfortNet services
are outside this supervisor guard. Keep the furnace's own protections in service.

### Run the native-only autotune checks

Use a POSIX development machine with a C++20 toolchain, Ninja, and ESPHome
**2026.11.1** installed in the Python environment. From the repository root:

```sh
python tests/run_autotune_host.py
```

The runner checks the exact version, builds a standalone ESPHome host program
in a temporary directory, and runs each scenario in a fresh process. It never
uses the production configuration, ComfortNet, physical outputs, Home
Assistant, or an upload endpoint. Each scenario selects a heat-only or
cool-only stock PID and an in-memory sink. No room calls or companion overrides
can drive it. Start requires explicit mode, fresh inputs, simulated bus-ready,
and four simulated open proofs. Faults latch the sink off: invalid or stale
sensor, lost bus or damper proof, timeout (120 simulated seconds), explicit
cancel, or a safety clamp including near-target cutoff. Supply derating aborts
the heat fixture as well. These are scripted gate and lifecycle checks, not
plant-model tuning, equipment tests, or proof of hardware timing.

In the pinned source, the public PID actions start autotune or reset the
integral term; there is no public cancel action or method. The tuner advances
on sensor deliveries even with climate OFF. The cancel scenario latches the
sink off, calls climate OFF, and restores Kp 0.4, Ki 0.00015, and Kd 0.0 through
the public setters and checks all three getters. An externally supplied
synthetic waveform then lets the unfinished tuner complete and overwrite
those gains while stock output and the gated sink stay zero. This waveform
checks the lifecycle with the sink disarmed; no clamp is bypassed. Restoring
again after completion survives another sample but is not a cancellation
strategy. The fixture exits rather than rearming that instance. A fresh
process with the same host preferences starts at the configured baseline,
even after deliberately leaving non-baseline runtime gains in RAM and syncing
climate state. Stock preferences store settings such as mode and setpoint,
not PID gains. No trial value is written to configuration or promoted.

### Before any physical or live commissioning

No live tuner or enable switch is included. Do not consider supervised live
autotune until shadow zoning has been reviewed, every damper has continuously
monitored open-position proof, and airflow and static pressure are within
equipment limits. Require fresh equipment-side proof of control and command
application, independent of local queue/cache acceptance, with a verified
stop or lease-expiry path on loss of control. Require exclusive authority over
one selected heat or cool mode, with no room calls, overrides, manual commands,
or competing controllers. Verify fail-closed cancellation and stable baseline
restoration on the exact deployed version. Keep all board and supervisor
protections; if a clamp prevents oscillation, abort rather than relaxing it.
No physical testing or deployment was performed for these checks.

Contributors will want to install esphome and pre-commit, then install pre-commit hooks for your forked repo:

```bash
pip install -U esphome pre-commit  # Install required python packages
cd esphome-comfortnet  # CD into the directory where you cloned your forked esphome-comfortnet repo
pre-commit install  # Enable pre-commit hooks to run prior to any commit
```

### Testing Local Changes

The esphome CLI can be used to compile and install changes to YAML and/or code via the `esphome config|compile|run` commands. The provided `example-local.yaml` file provides a simple example of how to build with all local changes like this; just add a `secrets.yaml` file to the root of your checked-out repo and run `esphome compile example-local.yaml` to test compilation of your configuration and code changes. You can use the `esphome config example-local.yaml` command to see the results of any config updates, or the `esphome run example-local.yaml` command to deploy your changes to an ESPHome-capable device over Wi-Fi or USB.

When using a remote external component, ESPHome may continue using its cached checkout for up to a day. If a build still reports the removed `format_hex_pretty` helper, force an external-component refresh (set its `refresh` option to `always`) or compile the local checkout with `example-local.yaml`.

## License

ESPHome-ComfortNet
Copyright (C) 2025  PseudoResonance

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <https://www.gnu.org/licenses/>.
