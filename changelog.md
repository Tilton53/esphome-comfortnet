# Changelog

## Unreleased

- Make the thermostat temperature publisher own a single explicit hallway
  source state (genuine, fallback, or unavailable). The publisher selects the
  source, applies the widened PID deadband before publishing, and resets the
  PID integral and cached demand on every source transition. The climate
  on_control hook is restored to its original mode/target autotune-cancel
  behavior with no fallback code. The supervisor independently rechecks return
  freshness and accepts the fallback only while it matches the published
  source; the estimated hallway feeds only the central PID demand branch and
  never room calls, damper closures, Dry mode, manual overrides, or
  diagnostics. Pair capture requires a valid delivered hallway sample and also
  pairs on a valid hallway arrival against a fresh return. A focused host test
  covers outage/recovery sequencing, the scoped PID gate, and source-level
  wiring assertions.

## Commit history

Entries are listed newest first and describe what each commit changed at the time, including changes superseded by later commits.

### 2026-11-29

- `865d639` — Report manual PID autotune start blockers and retry progress to
  a Home Assistant diagnostic text sensor. Retry temporary readiness failures
  every 30 seconds for up to five minutes without changing trial interlocks.
- `c4369f9` — Expand the commented Home Assistant site configuration examples.
- `5fbf89f` — Refresh both ESPHome Git sources on each run when tracking a branch.
- `7c3ead3` — Complete single-file furnace deployment by adding the shared Git
  package, C++ support component, and working-tree development entry point.
- `e3f1c26` — Switch the Home Assistant device configuration to fetch shared
  configuration and components from one configurable Git revision.
- `d55131c` — Add default-off, manual-only Home Assistant PID autotune. Gate the
  heat-only trial on commissioned fixed-open airflow and fresh furnace status,
  publish proposed gains to Home Assistant History without changing the normal
  PID, and log interruption and reboot recovery. Split the furnace configuration
  into site packages and reuse templates for sensors, timers, outputs, and
  damper placeholders while preserving entity IDs, control timing, and demand
  behavior outside autotune.
- `71c88e8` — Inhibit supervisory heat on missing, invalid, or stale Dallas
  supply-air readings while preserving heat derating and demand leases. Verify
  autotune abort gating and gain restoration in an isolated ESPHome 2026.11.1
  harness; leave live autotune disabled.
- `63d889c` — Document ComfortNet primary thermostat and coordinator mode.
- `c7aaa20` — Add four configurable shadow room requests with per-room delivery
  freshness and supervisor comparison logs. Leave legacy commands and unwired
  damper placeholders unchanged, and document damper commissioning prerequisites.
- `e2b2c6c` — Refresh the imported hallway temperature entity on reconnect and
  renew each 15-minute temperature or humidity buffer only on a valid source
  delivery. Home Assistant can replay a stored reading, so the timeout tracks
  delivery freshness, not measurement age. Log hallway PID demand, the strongest
  room request, final HVAC requests after limits, and separately furnace-reported
  airflow. Label Building Thermal Rate samples by stable commanded heating,
  cooling, or idle windows without changing PID gains. Commands do not confirm
  equipment runtime.
- `60f1a40` — Switch the hallway temperature import to `sensor.home_current_temperature`.
- `60af09b` — Expose 12 furnace PID and thermostat settings as read-only ESPHome
  sensors for Home Assistant History. Set Ki to 0.00015, deadband thresholds to
  −0.05 °C and +0.1 °C, and the deadband Ki multiplier to 0.5.
- `3ab4750` — Backfill the changelog with earlier ComfortNet changes.
- `6b7154b` — Lower the default hallway-to-return-air temperature difference allowed before heating or cooling is inhibited from 10 °F to 5 °F.
- `5d815de` — Buffer hallway temperature and humidity for up to 15 minutes; add setpoint and supply-air temperature limits to HVAC demand control.
- `093bc57` — Increase the primary node-list interval to 90 seconds and stop periodic node-list updates once the furnace is active.
- `556c491` — Increase the primary response timeout from 1.8 to 3 seconds.
- `67edf99` — Set Goodman menu polls to 15 seconds, primary demand refreshes to 5 seconds, and status polls and node-list renewals to 10 seconds.
- `9cbe22f` — Send primary node lists directly to the furnace, expect a reply, and increase the response timeout to 1.8 seconds.
- `65668f4` — Wait for a primary node-list response only when the outgoing frame expects one.
- `df277ec` — Broadcast node-list renewals only in active mode; use direct, acknowledged requests during startup.
- `d70c99a` — Broadcast primary node lists without waiting for ACKs and accept furnace replies with a broadcast source address.
- `7d2f6db` — Wait for control ACKs (`0x83`) and deduplicate queued node-type demand requests (`0x03`).
- `fd5caf8` — Route broadcast furnace demands through the primary transmit queue.
- `ff4d8e0` — Send primary furnace demands as node-type broadcasts instead of direct requests.
- `8c7d632` — Open the primary Ready-to-Receive (R2R) window after control ACKs so the furnace can send deferred replies.
- `33cb884` — Increase the primary node-list interval to 3 seconds and restore the 2-minute demand hold duration.
- `0617d68` — Send zero-demand frames only when a channel turns off, so idle cooling no longer clears active heat demand.
- `43428e1` — Refresh primary HVAC demands every 2 seconds and extend their hold duration to prevent expiration.
- `d25ccce` — Include the furnace MAC address and session ID in the primary R2R grant payload.
- `be29eca` — Extend the primary R2R receive window from 250 ms to 1 second and close it early on receipt.
- `7cb262c` — Use the packet number, rather than the message type, to identify R2R responses.
- `3365d0f` — Switch primary furnace telemetry requests back to direct addressing.
- `7e21515` — Use routed addressing for primary furnace telemetry and match the corresponding replies.
- `0eda673` — Open a primary R2R receive window after direct ACKs to collect deferred furnace responses.

### 2026-11-28

- `969222c` — Wait for the furnace node-list ACK before marking the primary controller active.
- `b729f45` — Use direct primary frames for the furnace and handle their ACKs.
- `c0bbe46` — Retry warm-reboot furnace rebind probes before restarting discovery.
- `76063ba` — Use the thermostat address as the source for primary application frames.
- `2feed23` — Use the gas-furnace node type for filtered primary discovery.
- `94d98f8` — Accept routed furnace responses during the primary handshake.
- `46ebf09` — Probe for an already-assigned furnace when primary discovery goes unanswered.
- `7f9a419` — Accept additional furnace address-assignment echo headers while still checking the echoed assignment payload.
- `9fa65b8` — Stop resending primary address assignments after a timeout.
- `9ff9794` — Refine discovery and assignment retry handling, including late assignment ACKs.
- `b8fb66f` — Retry unanswered primary discovery requests up to three total attempts before reporting an error.
- `d2f3794` — Enable primary mode in the Home Assistant example and enforce a minimum 100 ms primary transmit slot delay.
- `afb98f3` — Introduce experimental standalone primary coordinator mode for a Goodman gas furnace.
- `b19d6bd` — Refresh hallway temperature and humidity with separate Home Assistant actions and run the HVAC demand loop every 15 seconds instead of once a minute.
- `589cbee` — Request fresh hallway sensor values shortly after Home Assistant connects.
- `f254330` — Add a Home Assistant furnace controller example with imported sensors and HVAC demand logic.
- `cf6c8db` — Allow dehumidification demand commands to be sent to the furnace.
- `dab3073` — Add targeted polling for known Goodman ComfortNet user-menu pages.

### 2026-11-26

- `9f16617` — Use string-based hexadecimal formatting for ComfortNet packet and payload logs.
- `7b40335` — Add controls to automatically scan the full ComfortNet user menu.
- `20e00a3` — Correct the ComfortNet text sensor namespace used by code generation.
- `86ab8c2` — Add controls to navigate the ComfortNet user menu.
- `77cdde7` — Add controls for reading ComfortNet user-menu data on demand.
- `51d3840` — Add support for testing six-byte user-menu requests.
- `44a2bd5` — Remove automatic user-menu probes; capture and log GETCFG responses for diagnosis.
- `2b79de8` — Expand menu probing to 32 menu, item, and action combinations and log the matching replies.
- `07fff08` — Switch the post-join menu root request to `GET_USER_MENU` (`0x41`) and log its `0xC1` reply.
- `7b70a54` — Move the initial user-menu root request from discovery to the network-join path.
- `ab76caa` — Queue a user-menu root request after furnace discovery.
- `5385326` — Log unrecognized furnace MDI responses for diagnosis.
- `59ff7d8` — Correct poll queue scheduling so the direct-poll fallback can send requests.
- `8d4e48d` — Fall back to direct polling when the coordinator does not send R2R grants.
- `b397510` — Treat coordinator traffic as confirmation of the ComfortNet device address.
- `90e2b50` — Add a diagnostic sensor for queued ComfortNet messages.
- `8cce9a2` — Expose ClimateTalk command services through the ESPHome API.
- `ee883d0` — Correct support for custom ComfortNet climate presets and fan modes.
- `84ce857` — Raise the minimum ESPHome version to 2026.11.0.
- `c810e9c` — Fix ComfortNet logging format issues.
- `08d5cd1` — Switch packet and command payload logging to buffer-based hexadecimal formatting.

### 2025-06-10

- `367793f` — Make the ClimateTalk protocol version configurable.

### 2025-06-08

- `a5b5b62` — Add initial ClimateTalk communication and state readouts.

## Primary thermostat / coordinator mode (ClimateTalk 2.0 / Goodman ComfortNet)

### Summary

Implemented and stabilized standalone Primary System Controller / Thermostat (Subnet 0x01, Coordinator 0xFF, Thermostat 0x01) operation for Goodman/Daikin ClimateTalk 2.0 furnaces (PCBKF202 / GMVM97) without an external OEM thermostat on the bus.

### Protocol and handshake fixes

• Discovery & Warm-Reboot Re-Binding (0x79 / 0xF9 / 0x7A / 0xFA):
	• Configured AutoNet discovery (0x79) to probe with wildcard (0x00) followed by GAS_FURNACE (0x02) using ClimateTalk 2.0 packet numbering (0x20).
	• Fixed SET_ADDRESS_RESPONSE (0xFA) validation to accept unassigned (src=0x00, subnet=0x00), assigned (src=0x01, subnet=0x02), and routed (src=0xFF, subnet=0x01) header pairs while verifying the echoed 19-byte MAC + Session ID assignment payload.
	• Added warm-reboot re-bind support (ADVERTISING_UNCONFIRMED) via unicast SET_NETWORK_NODE_LIST (0x14) and GET_IDENTIFICATION (0x0E) probing so ESP32 restarts re-acquire an already-assigned furnace in ~500 ms.
• Network Node List (0x14 → 0x94) & Session Stability:
	• Updated build_primary_node_list_() to index nodes by address (payload[0x01] = NodeType::GAS_FURNACE).
	• Restricted SET_NETWORK_NODE_LIST (0x14) to startup/admission states (ADMITTING_FURNACE and ADVERTISING_UNCONFIRMED); disabled periodic 0x14 broadcasts once ACTIVE to prevent resetting the furnace's active thermal demand register mid-cycle.
• R2R Token Passing (0x00) & Deferred Response Handling:
	• Formatted Coordinator R2R grants (MsgType 0x00, PktNum 0x20) with the 17-byte session-addressed payload ([0x00, Furnace_MAC(8), Furnace_SessionID(8)]) and extended the R2R receive window (PRIMARY_R2R_RX_WINDOW_MS = 1000 ms, closing early on RX) to retrieve deferred 0x8E, 0x81, 0x82, and 0xC1 responses cleanly.
• HVAC Demand Control (0x03 → 0x83):
	• Routed SET_CONTROL_COMMAND (0x03) via Dest = 0x00 (Broadcast), Src = 0x01, Subnet = 0x02, SendMethod::NODE_TYPE (0x02), Param1 = 0x02 (GAS_FURNACE) with expects_response = true and matched 0x83 replies from both Src = 0x00 and Src = 0x01.
	• Deduplicated queued 0x03 commands by SendMethod::NODE_TYPE to prevent queue buildup.
	• Added transition tracking (last_sent_*) in primary_schedule_demands_() so inactive channels (Cool, Aux Heat, Fan) send a single 0% shutoff frame when turning off without spamming 0% frames that cancel active Heat demands.

### Bus timing and polling cadence

• PRIMARY_RESPONSE_TIMEOUT_MS: Increased to 3000 ms to accommodate Device-Type routed 0x83 turnaround latency (~1.1–2.7s) without triggering false retries or bus collisions.
• PRIMARY_DEMAND_INTERVAL_MS: Adjusted to 5000 ms (paired with 0x20 2-minute demand hold duration).
• PRIMARY_STATUS_INTERVAL_MS: Adjusted to 10000 ms.
• GOODMAN_MENU_POLL_INTERVAL: Adjusted to 15000 ms.

### Verification

• Confirmed clean startup/rebind, 0x8E identification (Goodman 0x0014, GMVM971005CNAA / PCBKF202), 9-page Goodman user-menu (0xC1) polling, continuous 100% heat demand retention, burner ignition (80% → 35% modulation), and blower ramp-up (320 → 639 ft³/min) with zero packet retries or timeouts.
