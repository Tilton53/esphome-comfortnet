# esphome-comfortnet [![Made for ESPHome](https://img.shields.io/badge/Made_for-ESPHome-black?logo=esphome)](https://esphome.io)

This [ESPHome](https://esphome.io) external component monitors and controls compatible ComfortNet HVAC equipment over the local ClimateTalk RS-485 bus. Depending on the equipment, connect through the RJ-11 diagnostic port or the 1/2/R/C thermostat terminals. Once installed, the firmware exposes entities and commands through the ESPHome API without requiring a vendor cloud connection. Git-backed builds still need access to GitHub to fetch their dependencies.

This package and the DaikinSkyport integration can coexist if desired.

For changes by revision, see the [changelog](changelog.md). This project was inspired by [ESPHome-Econet](https://github.com/esphome-econet/esphome-econet), but the protocols and firmware are not interchangeable.

## Protocol Resources

[ComfortNet-HVAC-ESP32](https://github.com/smurf12345/home-assistant/tree/main/ComfortNet-HVAC-ESP32) debug script provided the initial start and proof of concept.
[Net485](https://github.com/kpishere/Net485) was an invaluable resource in getting an idea of a real implementation of the ClimateTalk protocol.
Thank you to [rrmayer's ClimateTalk documentation](https://github.com/rrmayer/climate-talk-web-api/tree/master/docs/spec) for being maybe the last place on the internet where old Climate Talk documentation is available.

## Equipment compatibility

The repository includes equipment packages for thermostats, furnaces, and heat pumps. These are not a model compatibility list: supported commands and telemetry depend on the specific board and ComfortNet implementation. The base package joins an existing coordinator by default. Experimental primary mode uses a Goodman-specific profile; it is not a generic ClimateTalk coordinator. See the [coordinator design notes](docs/coord-primary.md) for protocol details and use the configuration defaults documented below.

## Required ESPHome Hardware

For the supplied configurations, use an ESP32 with an RS-485 interface, suitable wiring for your equipment, and a power supply rated for the ESP hardware. The M5Stack K045 is one example of a kit that combines an ESP32 and an RS-485 interface. Check the board and UART pins before building.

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

The committed examples target ESP32 with ESP-IDF. The C++ component also has Arduino code paths, but this repository does not ship an ESP8266 configuration. ESP8266 or Arduino setups need their own board, framework, and UART configuration.

## Software Installation

Choose the entry point that matches how you intend to use the controller:

| Entry point | Use | ESPHome minimum |
| --- | --- | --- |
| [`example-local.yaml`](example-local.yaml) | Standalone integration using local code and the thermostat, furnace, and heat-pump packages. Include only the equipment packages you need. | 2026.11.0 |
| [`homeassistant.yaml`](homeassistant.yaml) | Git-backed furnace thermostat with site-specific PID, probes, and Home Assistant inputs. Review its primary-mode and autotune settings before building. | 2026.11.1 |
| [`homeassistant-local.yaml`](homeassistant-local.yaml) | Local development version of the furnace thermostat. Uses the shared defaults rather than the site overrides in the Git-backed example. | 2026.11.1 |

For alternative software installation methods and details on how to customize your configuration, check out [the ESPHome-Econet detailed Software Configuration and Installation Guide on their wiki](https://github.com/esphome-econet/esphome-econet/wiki/Initial-ESPHome%E2%80%90econet-Software-Configuration-and-Installation). Please make sure to replace any references to ESPHome-Econet with ESPHome-ComfortNet though!

## ClimateTalk command services

The [base package](comfortnet_base.yaml#L44) registers the following Home Assistant API services. These are low-level ClimateTalk commands; only call them for equipment that supports the requested function. The furnace thermostat package rejects manual furnace demand calls by default because its supervisor owns demand. Setpoints are integer Fahrenheit values. System mode values are `0` = off, `1` = cool, `2` = auto, `3` = heat, and `4` = backup heat. Thermostat fan-key state is `0` = auto or `1` = manual; `demand` is the one-byte value required by the protocol for manual selection.

| Service | Arguments | Purpose |
| --- | --- | --- |
| `thermostat_set_heat_setpoint` | `temperature_f` | Set thermostat heat setpoint (40–100 °F). |
| `thermostat_set_cool_setpoint` | `temperature_f` | Set thermostat cool setpoint (40–100 °F). |
| `thermostat_set_system_mode` | `mode` | Change thermostat operating mode. |
| `thermostat_set_fan_key` | `state`, `demand` | Select automatic or manual thermostat fan operation. |
| `thermostat_set_hold_override` | `enabled` | Enable or disable thermostat hold override. |
| `furnace_set_heat_demand` | `demand_percent`, `duration_minutes` | Issue furnace heat demand. |
| `furnace_set_cool_demand` | `demand_percent`, `duration_minutes` | Issue furnace cool demand. |
| `furnace_set_backup_heat_demand` | `demand_percent`, `duration_minutes` | Issue backup-heat demand. |
| `furnace_set_defrost_heat_demand` | `demand_percent`, `duration_minutes` | Issue defrost-heat demand. |
| `furnace_set_aux_heat_demand` | `demand_percent`, `duration_minutes` | Issue auxiliary-heat demand. |
| `furnace_set_fan_demand` | `mode`, `demand_percent`, `duration_minutes` | Issue timed furnace fan demand. |

Demand commands accept 0–100 percent and a 1–15 minute refresh duration. Fan-demand modes are `0` = manual, `1` = cooling, `2` = heating, `3` = auxiliary heat, `4` = emergency heat, and `5` = defrost. Demand commands are temporary requests to the equipment, not substitutes for the thermostat's normal mode/setpoint controls; the equipment may reject unsupported requests.

The `ComfortNet Queued Messages` diagnostic sensor reports the pending request queue depth. It includes a request that has been transmitted but is still awaiting its protocol response; it does not include scheduled polls that have not yet entered the pending queue.

## Home Assistant furnace configuration

Copy only [`homeassistant.yaml`](homeassistant.yaml) into your ESPHome device
directory (next to your existing `secrets.yaml`). Use ESPHome **2026.11.1** or
later; the workflow was tested with 2026.11.1. No repository checkout, package
YAML, or C++ headers are needed in the device directory.

> **Review before flashing:** The published site example inherits experimental
> primary mode and explicitly opts into fixed-open heat autotune commissioning.
> Set `comfortnet_primary_mode: "false"` if an existing coordinator owns the
> bus. Set `pid_autotune_fixed_open_heat_commissioned: "false"` unless your site
> meets the [commissioning prerequisites](#manual-pid-autotune-in-home-assistant).
> Leave manual furnace demand commands disabled when using this supervisor.

1. Keep `wifi_ssid`, `wifi_password`, and
   `comfortnet_furnace__encryption_key` in the device directory's
   `secrets.yaml`. Reuse the existing API key for an existing device. Do not
   commit this file or put real credentials in the device YAML.
2. Set site substitutions in your copy of the device YAML. Use the existing
   node name (`name`) when migrating. Override `tx_pin`, `rx_pin`, `one_wire_pin`,
   and the quoted hexadecimal `return_probe_address`,
   `after_cleaner_probe_address`, and `supply_probe_address` to match the site.
   Set `hallway_temperature_entity`, `hallway_humidity_entity`, and
   `room_1_entity` through `room_4_entity` for your Home Assistant sources.
   Imported temperatures must be delivered in °F and humidity in percent.
   `pid_kp`, `pid_ki`, and `pid_kd` are optional gain overrides; they also drive
   the matching read-only History sensors. The [shared package defaults](packages/furnace_site/homeassistant.yaml)
   retain the original example's settings, including its experimental primary
   mode. Review `comfortnet_primary_mode` for your installation; don't enable
   primary mode on a shared bus with another coordinator.
3. The published example sets [`comfortnet_repo.ref`](homeassistant.yaml#L6) to
   `main`, with `refresh: 0s` for both the remote YAML package and the external
   components. ESPHome checks both sources on each run. To make builds
   reproducible, replace `main` with a validated full commit SHA. The fetches
   are independent, so a moving branch does not guarantee matching revisions.
4. Run `esphome config homeassistant.yaml` and `esphome compile homeassistant.yaml`
   (or validate and build in ESPHome Device Builder) before considering an install.

For working-tree development, use [`homeassistant-local.yaml`](homeassistant-local.yaml)
from the repository root with a local `secrets.yaml`. It loads the same shared
configuration and components without fetching them from Git, but does not
inherit the Git-backed example's overrides. Copy any site overrides you want
to exercise into your local configuration. Both entry points default to the
same device name; use only one for that device.

The shared package loads these YAML files from the selected repository revision:

| Area | Packages |
| --- | --- |
| Sensors and history | [Hallway inputs](packages/furnace_site/hallway_inputs.yaml), [duct and thermostat sensors](packages/furnace_site/duct_and_thermostat_sensors.yaml), [PID history](packages/furnace_site/pid_history.yaml), [thermal diagnostics](packages/furnace_site/thermal_diagnostics.yaml), [controller diagnostics](packages/furnace_site/controller_diagnostics.yaml) |
| Climate and commissioning | [PID climate and outputs](packages/furnace_site/pid_climate.yaml), [manual autotune](packages/furnace_site/autotune.yaml), [commissioning controls and damper placeholders](packages/furnace_site/commissioning.yaml) |
| Demand and schedules | [Central supervisor](packages/furnace_site/supervisor.yaml), [cycle and cutoff settings](packages/furnace_site/thermal_cycle_settings.yaml), [hourly fan circulation](packages/furnace_site/hourly_fan_runtime.yaml) |

The supervisor remains the single ComfortNet demand writer for this thermostat
configuration. The other packages provide inputs, controls, and diagnostics.

### Heat/cool cycle protection and PID cutoffs

The controller exposes three saved Home Assistant configuration numbers:

| Control | Shared default | Git-backed site override | Initial-value substitution |
| --- | --- | --- | --- |
| Minimum Heating and Cooling Off Time | 5 min | 10 min | `hvac_min_off_minutes` |
| PID Minimum Heat Demand | 15% | 35% | `pid_min_heat_percent` |
| PID Minimum Cool Demand | 15% | 35% | `pid_min_cool_percent` |

The off timer starts at boot and restarts when the controller accepts a zero
demand after heating or cooling. It blocks new heat/cool calls, including mode
reversals, but never holds a call on. The timer tracks local command acceptance,
not verified equipment stop time, and does not replace onboard protection.
Fan and Dry requests are unaffected. A commissioned relay autotune trial must
wait for the lockout before starting but manages its own pulses once active.

The cutoffs apply to raw PID output before rounding and before independent
room demand is combined. A PID value below its cutoff contributes no positive
demand; zero-demand frames can still clear active leases. Existing safety and
near-target limits still apply. Set a control to 0 to disable its timer or cutoff.
Use the substitutions in [`homeassistant.yaml`](homeassistant.yaml#L53)
to change initial values; saved Home Assistant settings take precedence.

### Hourly fan circulation

In Home Assistant, set **Minimum Fan Runtime per Hour** to 0–60 minutes. The
setting is saved on the controller; 0 (the default) disables automatic circulation.
**Fan Runtime Last Hour** shows the measured minutes from the last complete
hour. The hourly windows start with the first usable furnace status after boot,
not at the top of the clock hour. Runtime comes from blower status and airflow,
so heating, cooling, fan-only, and blower run-on all count.

If the previous hour was short, the supervisor uses the existing **Fan-Only
Demand** speed during idle time in PID or Auto Heat/Cool mode. Heating and
cooling requests take priority and their blower runtime also pays down the
shortfall. The controller never changes the selected mode to run circulation.
There is no automatic top-up in Off, Dry, manual Fan Only, or during autotune.
An hour with a gap in usable blower telemetry is reported as unknown rather than
zero; automatic top-up requires a complete preceding hour and fresh telemetry.
If the supervisor requests a top-up but blower status and airflow do not confirm
operation within one minute, it stops automatic circulation and logs
`hourly_fan_unconfirmed=1`. A later report of blower operation clears the block.
The timeout does not interrupt independent fan or heat/cool requests.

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
not command acknowledgments. The Home Assistant supervisor configuration rejects the inherited low-level
manual furnace demand services; standalone configurations retain their defaults.
Keep the furnace's own protections in service.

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

### Manual PID autotune in Home Assistant

**Manual start only.** The shared furnace package disables commissioning by
default; the Git-backed site example explicitly enables it. The two
configuration buttons, **Start PID Autotune** and **Stop PID Autotune**, are
present even when Start is gated. Boot, API connect, and a restored thermostat
mode or setpoint cannot start a trial.
Use [homeassistant-local.yaml](homeassistant-local.yaml) to test unpublished
changes from the working tree. The Git-backed [homeassistant.yaml](homeassistant.yaml)
can only fetch a published revision; keep the package and component on the
same revision.

- Leave `pid_autotune_fixed_open_heat_commissioned` at `false` on unreviewed
  equipment. Only a separately reviewed installation with fixed-open duct
  paths, verified airflow/static pressure, an isolated primary with no competing
  controller or alternate demand writer, and verified zero-request and lease
  behavior is eligible for the local firmware opt-in. The four damper switches
  are logic placeholders, **not** open-position proof. Do not use this opt-in
  with moving dampers or infer airflow from a switch state.
- For a commissioned trial, choose **Heat** on **Furnace Thermostat** and
  **PID** on **Furnace Operating Override**, with a valid target. Press **Start
  PID Autotune** while the last normal supervisor request and the board are idle.
  The firmware rejects starts lacking fresh agreeing hallway/return readings,
  an unclamped supply reading, primary authority, or a fault-free, idle furnace
  snapshot. Hallway freshness means HA delivery within 60 s, not measurement
  age; the return and supply limits are 35 s. A source that does not publish
  while its temperature is unchanged can make the trial abort. Do not change
  the mode, target, dampers or override while running.
- **PID Autotune Start Status** is a Home Assistant diagnostic text sensor
  showing the first blocking check, the attempt number, and whether a retry is
  pending, rejected, canceled, or timed out. One Start press checks immediately,
  then at 30-second slots through five minutes (at most 11 attempts). A late
  final slot is skipped, not run after the deadline. Pressing Start again while
  waiting does not add an attempt or extend the deadline. Waiting does not take
  over furnace demand: normal supervision continues.
- Retries recheck all prerequisites. Sensor delivery or disagreement, closed
  damper placeholders, supply guard, proximity to target, and transient primary
  authority, board status, faults, competing demand or non-idle conditions can
  retry. An uncommissioned or non-primary configuration, latched coordinator
  conflict, invalid mode or target, active/locked/recovering trial, disconnected
  API at Start, and preference errors do not retry. **Stop PID Autotune**, a
  mode, override or target change, or an observed native API client disconnect
  cancels the pending request; restoring settings or reconnecting does not resume it.
  Reboot also clears it. Once armed, the trial never retries automatically,
  including after an abort or completion.
- This is **furnace HEAT only**. Cool/Auto/Off are not alternate trial modes.
  Furnace Cool Actual is checked for inactivity; it does not establish outdoor
  unit control, actual compressor state, airflow, or anti-short-cycle timing.
  Cooling needs independent verification of those items before it can be added.
- The supervisor suppresses room contributions, override demands and automatic
  damper closures during the trial. Nonzero relay requests are capped at 10%,
  can advance on the existing 15 s pass, and expire on a 20-minute trial limit.
  The supervisor also checks for aborts every 250 ms; it can drop demand sooner
  but cannot raise it between full passes. Supply derating or cutoff, and the
  existing near-target limits, can prevent a usable oscillation. Local queue
  acceptance is never confirmation: the firmware requires a fresh direct
  primary furnace `0x82` snapshot (age under 25 s), with new board data to confirm
  each relay phase within 35 s. The board must report heat active and the
  selected request, or idle on the off phase. Verify the particular board's
  status format and response before commissioning. Unrecognized or missing
  telemetry is not treated as zero.
- Press **Stop PID Autotune** to cancel, and set the thermostat to **Off**
  before using the existing **Restart ESP** button if there should be no normal
  heat call after recovery. Every trial outcome (including a proposal) locks
  normal demand until a manual restart. It requests zero; it does **not**
  physically shut down equipment. Primary trial requests use a one-minute lease
  field rather than the normal two-minute field. Frames already transmitted,
  bus loss, firmware stalls, and the board's treatment of leases can delay or
  prevent stopping. Keep equipment safeties in service; do not rely on the UI
  as an emergency stop. If status is missing, stopped is unknown.
- The exact-version standalone ESPHome tuner reports review-only gains to the
  device log and the **PID Autotune Proposed Kp**, **Ki**, and **Kd** template
  sensors when it returns a valid proposal. In Home Assistant History, select
  those entities to compare proposals with the configured PID gain sensors.
  Recorder must include them and receive the result before the controller
  restarts. The sensors start without a result after reboot; previously recorded
  values remain in Home Assistant subject to its retention settings. Aborted
  trials do not publish gains, and the thermostat PID never receives trial
  gains. No result or arm state is saved on the controller. A one-byte device preference is synced and
  read back before arming and updated on stop. At boot the device logs the prior
  reason (including a shutdown hook or unknown reset/power interruption when
  applicable), even without a connected HA log client. It requests zero until
  a newer, fresh, fault-free idle snapshot reports **both** furnace actuals
  zero. Only then does it clear the record and allow normal supervision again.
  Recovery never auto-restarts or reboots the device. Erased/unreadable device
  storage cannot reconstruct a prior trial.

The native fixture also exercises the production trial state machine and
preference recovery, separate from the original stock PID lifecycle fixture.
Host tests and a firmware compile are not tests of ComfortNet bus timing,
physical airflow, lease enforcement or actual furnace shutdown.

## Contributing

Report issues on the [GitHub issue tracker](https://github.com/Tilton53/esphome-comfortnet/issues). From the repository root, install the development requirements and pre-commit hooks:

```bash
python -m pip install -r requirements.txt
pre-commit install
```

### Testing Local Changes

The esphome CLI can be used to compile and install changes to YAML and/or code via the `esphome config|compile|run` commands. The provided `example-local.yaml` file provides a simple example of how to build with all local changes like this; just add a `secrets.yaml` file to the root of your checked-out repo and run `esphome compile example-local.yaml` to test compilation of your configuration and code changes. You can use the `esphome config example-local.yaml` command to see the results of any config updates, or the `esphome run example-local.yaml` command to deploy your changes to an ESPHome-capable device over Wi-Fi or USB.

For the furnace site logic, the standalone C++ tests cover room shadow requests, the supply heat guard, hourly fan runtime, and the thermal cycle guard. From the repository root with a C++20 compiler:

```sh
(
  set -eu
  build_dir=$(mktemp -d)
  trap 'rm -rf "$build_dir"' EXIT
  for src in tests/*_test.cpp; do
    c++ -std=c++20 "$src" -o "$build_dir/test"
    "$build_dir/test"
  done
)
```

Run the separate [native autotune checks](#run-the-native-only-autotune-checks) with the exact ESPHome version specified there. Neither test path deploys firmware or verifies physical equipment behavior.

## License

ESPHome-ComfortNet
Copyright (C) 2025 PseudoResonance

Copyright (C) 2026 Tilton53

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
