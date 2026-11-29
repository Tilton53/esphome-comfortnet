# Primary Thermostat / Coordinator Mode

> **Status:** experimental implementation added, disabled by default. It follows
> the Goodman-specific profile supplied for this installation. Validate on an
> isolated bus; this is not a generic ClimateTalk coordinator implementation.

## Goal

Add an opt-in Goodman primary-thermostat operating role for the ComfortNet
interface. The existing coordinator-assigned client behavior remains available
as the default and as a rollback path. The primary role must be implemented as
a distinct ClimateTalk network state machine; changing only the local device
type or forcing a subnet is not sufficient.

This is a Goodman-specific profile, not a change to the generic ClimateTalk
subnet enum. Its configured profile is thermostat node type `0x01`, primary
subnet `0x01`, coordinator address `0xFF`, broadcast address `0x00`, and furnace
equipment subnet/address `0x02`/`0x01`. Keep these as profile-level settings.
Primary mode can be enabled by setting `comfortnet_primary_mode` to `"true"` in
[`homeassistant.yaml`](../homeassistant.yaml); keep the default `"false"` outside
isolated testing.

## Current implementation and evidence

- [`homeassistant.yaml`](../homeassistant.yaml) sets the local node type to
  thermostat (`0x01`). This changes the advertised equipment type only.
- [`comfortnet.cpp`](../components/comfortnet/comfortnet.cpp) implements a
  coordinator-assigned client: it answers discovery, waits for `SET_ADDRESS`,
  adopts the address/subnet/session provided by the coordinator, and responds
  to R2R slots. Its normal loop has a direct-poll fallback when R2R is absent.
- The earlier [`menu.log`](../menu.log) capture shows the node joining at
  address `0x02` on subnet `0x02`, followed by routed furnace demands. The
  furnace reports nonzero heat demand while actual heat and airflow remain
  zero. That capture predates the thermostat node-type override and is not
  evidence that primary mode has been tested.
- The generic enum in [`types.h`](../components/comfortnet/types.h) labels
  `0x01` maintenance and `0x02` Version 1. Do not silently change those shared
  meanings. Use a clearly named Goodman-specific profile override and verify
  its packet interpretation against the target-board trace/specification.

### Experimental implementation currently present

The opt-in flag is forwarded from `comfortnet_primary_mode` in
[`homeassistant.yaml`](../homeassistant.yaml) through
[`comfortnet_base.yaml`](../comfortnet_base.yaml) to the component's
`primary_mode` option. It is off by default. When enabled, the current branch:

- advertises thermostat node type `0x01` and initializes a random session ID.
  Discovery and assignment use source `0xFF`. Primary requests use packet
  byte `0x20` except for the experimental R2R request. Furnace application
  requests use direct addressing from `0x01` to `0x01` on equipment subnet
  `0x02`, without device-type routing;
- listens without transmitting for 15 seconds so the ESPHome API logger can
  attach. Then it sends up to two `0x79` requests: wildcard `0x00` first,
  gas-furnace filter `0x02` second. Each has a 1.5-second reply window and
  only a furnace `0xF9` is accepted.
  It sends `0x7A` once, using the reply's MAC and session ID to propose the
  configured equipment subnet/address;
- after a matching `0xFA`, starts sending the 16-byte node list (starting
  `01.01.02.01`) from `0xFF` directly to furnace `0x01` on equipment subnet
  `0x02`, on a 1.2-second schedule. A matching `0x94` or same-type `0x14`
  dataflow ACK enables status polls and demand lease refreshes. Empty direct
  R2R requests use coordinator source `0xFF` and packet byte `0x00` without
  retries; a read ACK schedules one followed by a 250 ms listen window for
  deferred data;
- if no matching `0xFA` arrives within 1.2 seconds of transmitting `0x7A`,
  starts sending unicast `0x14` with the proposed assignment but keeps network
  status offline and withholds equipment commands until a node-list ACK arrives;
- if discovery receives no `0xF9`, schedules the proposed node list every
  1.2 seconds and sends direct `0x0E` probes after actual node-list
  transmissions. A matching `0x8E` or a same-type direct dataflow ACK shows
  reachability, not node-list admission. A matching node-list acknowledgement
  is still required before sending demands. After four
  unanswered probes, at least four transmitted node lists, and at least five
  seconds since the first list, it restarts discovery;
- updates demand values through the existing furnace demand APIs; zero demand
  remains zero in the MDI demand byte while the duration/mode fields remain
  present.

This is the requested literal experimental profile, not a validated coordinator
implementation. The primary role currently uses a lightweight timed scheduler
and a fixed one-furnace assignment; it does not yet implement a complete
multi-node CAVA election, address-confirmation/node-expiry table, or proven
Goodman R2R handshake. Do not enable it on a live bus until those behaviors have
been checked against the exact PCB firmware and a full reference trace.

To test the experimental path, change only `comfortnet_primary_mode` to
`"true"`, rebuild, and use an isolated bus. Return it to `"false"` to restore
the coordinator-assigned client path. This switch is compile-time YAML
configuration, not a runtime control.

The controller uses command IDs from [`types.h`](../components/comfortnet/types.h):
heat `0x64`, cool `0x65`, fan `0x66`, auxiliary heat `0x69`. Do not copy the
alternative pseudo-code's `0x62` cooling command: this repository defines
`0x62` as dehumidification demand.

This is still an experiment, not a verified production coordinator. In
particular, the 16-byte node-list encoding and the Goodman interpretation of
subnet `0x01` need confirmation against the board's actual trace. Primary mode
must remain disabled until the validation steps below pass.

### Latest debug-log diagnosis

[`furnace-controller-logs.txt`](../furnace-controller-logs.txt) reports hallway
temperature near 72.6–72.9°F and Dallas return near 18.5°C (about 65.3°F), a
7.3–7.6°F difference. This exceeds the configured 3°F agreement limit, so the
thermostat temperature proxy becomes NAN and heat/cool is intentionally gated
off until the sensor placement/calibration or limit is addressed.

Both captures contain repeated zero-demand MDI `0x0062` commands, which this
repo defines as dehumidification (cool is `0x0065`). The HA interval now sends
zero only to clear a prior accepted nonzero Dry request. The later API capture
shows `0x7A` but starts after the log client connects, so it cannot establish
whether `0x79`/`0xF9` occurred before attachment. Capture from reset on the
logger UART or tap the RS-485 bus to verify the actual startup sequence.

## Protocol facts to preserve

- Destination address `0x00` is broadcast; `0xFF` is the coordinator address.
- Node type and network role are separate: thermostat is `0x01`; network
  coordinator is `0xA5`. The coordinator role must not be inferred from the
  thermostat node type alone.
- Message `0x14` is `SET_NETWORK_NODE_LIST`, with response `0x94`; it is not
  automatically a generic heartbeat. The exact payload, transmission direction,
  cadence, and relationship to R2R must be confirmed before implementing it.
- Message `0x79` is node discovery. Startup behavior is still an explicit
  design decision: earlier instructions said a primary controller should not
  wait for another discovery, while the later draft includes a discovery
  broadcast. Verify the intended exchange from a known-good primary thermostat
  trace or board documentation.
- Routed commands use message `0x03` (`SET_CONTROL_COMMAND`), not `0x02`
  (`GET_STATUS`). With `NODE_TYPE` routing, parameter 1 selects the target node
  type; do not encode a node list or an equipment subnet in those route
  parameters.
- For furnace heat/cool demands, the command payload is command ID, duration,
  then demand. In the current helper, the duration byte is
  `duration_minutes << 4`; therefore `0x20` means a two-minute lease, not a
  16% demand. The final demand byte is percent multiplied by two. Fan demand
  has separate duration, fan mode, and demand fields.

## Planned work

The items below describe the implementation and remaining validation work.

### 1. Add an explicit operating-role/profile setting

- Add a role such as `coordinator_client` (current behavior) or
  `goodman_primary_thermostat` (new behavior).
- Keep the current behavior as the default until primary mode passes hardware
  validation.
- Keep device type, coordinator address, local address, subnet, and session ID
  as distinct fields. Avoid overloading `device_type` to imply coordinator
  behavior.
- Expose the Goodman-specific subnet/address choices only in the primary
  profile. Do not globally redefine the shared subnet enum.

### 2. Implement primary session and address ownership

- Generate an eight-byte session ID for the primary profile using the existing
  random-session helper; document whether the session persists across restart.
- Initialize the primary identity only after the startup bus-safety check.
- Implement the board-verified source address, subnet, and startup exchange.
  Do not accept or emit `SET_ADDRESS` frames with guessed MAC/session offsets.
- Define what happens if an existing coordinator or thermostat is detected:
  remain passive and report the conflict rather than transmitting as a second
  master.

### 3. Implement the coordinator network state machine

- Track the active node table using the format verified from a captured
  coordinator exchange. Do not assume the node list is a list of
  `[subnet,address]` pairs; the current client stores node-list entries as node
  types, so the payload representation must be confirmed.
- Implement the required address assignment and confirmation flow for the
  furnace using exact frame layouts and the target board’s session semantics.
- Implement coordinator-side node-list publication, R2R/token scheduling,
  address confirmation/renewal, packet sequencing, arbitration delays, and
  retry/timeout handling. Replace—not reuse—the client-only R2R grant handling
  where roles differ.
- An R2R request begins with payload code `0x00`, followed by the coordinator's
  eight-byte MAC representation and eight-byte session ID. The implementation
  uses a separate 100 ms minimum transmit guard for the experimental scheduler;
  validate this against the target bus trace.
- Preserve half-duplex UART/RS-485 turnaround and do not transmit while the
  bus is active. Physical device count does not remove arbitration requirements.

### 4. Integrate thermostat demand/status operation

- Route furnace commands using the verified coordinator path and the existing
  demand payload builder. Keep zero demand encoded as zero in the demand byte;
  retain the duration/mode fields.
- Refresh active and zero demands at the board-verified lease interval.
- Poll identification, status, and sensor data only within available R2R slots
  or the primary coordinator's validated request schedule.
- Keep the existing safety gates: no heat/cool on invalid sensors, conflicting
  requests, or lost network state.

### 5. Add tests and rollout safeguards

- Add unit tests for packet headers, CRC, session matching, address assignment,
  node-list parsing/building, R2R timing, command queue ordering, and timeout
  recovery for both roles.
- Add a packet-capture fixture from a known-good primary thermostat to validate
  each frame byte-for-byte before enabling transmission on hardware.
- Test with HVAC demand set to zero first. Verify stable network status and
  R2R; then test small heat/fan demands while monitoring requested demand,
  actual demand, airflow, fault state, and furnace menu status.
- Retain a configuration switch to return immediately to the existing
  coordinator-client mode. Keep primary mode opt-in until repeated cold boots,
  coordinator conflicts, and bus-disconnect recovery pass.

## Implementation-level design

### Configuration and state ownership

Add a role setting to the external component schema and C++ class. Avoid using
the existing `device_type_` field as a proxy for coordinator status.

```yaml
comfortnet:
  role: coordinator_client  # existing behavior; default
  # role: goodman_primary   # opt-in only after packet profile is verified
  device_type: 0x01
  primary_profile: goodman_board_v1
```

Suggested C++ state:

```cpp
enum class NetworkRole : uint8_t { COORDINATOR_CLIENT, PRIMARY_COORDINATOR };
enum class NetworkState : uint8_t {
  STOPPED, CLIENT_WAIT_DISCOVERY, CLIENT_WAIT_SET_ADDRESS,
  PRIMARY_PROBE, PRIMARY_STARTUP, PRIMARY_ACTIVE, CONFLICT, ERROR
};

struct NetworkProfile {
  NodeAddress local_address;
  Subnet local_subnet;
  NodeType local_node_type;
  NodeAddress coordinator_address;
  NodeAddress broadcast_address;
  // Filled from a verified board capture/spec; do not invent the node-list
  // payload layout or startup discovery payload here.
};
```

The component owns `session_id_`, `mac_address_`, node address/subnet, packet
number, coordinator/node-table state, and timeouts. The climate/output layer
owns demand percentages and asks the component to queue MDI control commands;
it must not construct packet headers itself.

#### Exact component integration points

1. [`components/comfortnet/__init__.py`](../components/comfortnet/__init__.py)
   adds a validated `role` option (default `coordinator_client`) and a named
   Goodman primary profile option. `to_code()` passes these to the component.
   Keep `device_type` as an independent field; the current default is diagnostic
   device type `0x1E`, while this furnace configuration overrides it to `0x01`.
2. [`components/comfortnet/comfortnet.h`](../components/comfortnet/comfortnet.h)
   adds `NetworkRole`, `NetworkState`, a `set_role()`/`set_primary_profile()`
   API, role-specific deadlines, and coordinator-owned node-table storage.
3. [`components/comfortnet/comfortnet.cpp`](../components/comfortnet/comfortnet.cpp)
   dispatches `setup()`/`loop()` to role policy while keeping shared UART framing,
   CRC, logging, and demand encoding common. Avoid duplicating the packet codec.
4. [`comfortnet_base.yaml`](../comfortnet_base.yaml) forwards the role/profile
   substitutions into the `comfortnet:` component configuration. The existing
   `api.services` remain demand entry points; they enqueue commands and do not
   transmit directly from an automation lambda.

### Primary node-table model

Before writing code, define one canonical in-memory entry independent of wire
format:

```cpp
struct NetworkNode {
  Subnet subnet;
  NodeAddress address;
  NodeType type;
  MacAddress mac;
  SessionId session;
  bool assigned;
  uint32_t last_seen_ms;
};
```

The Goodman serializer/parser converts this canonical model to the captured
`0x14` payload. The current `node_list_` is a flat array of node types indexed
by address; replace it only inside primary-profile code, or introduce explicit
conversion functions. Do not store one wire representation and reinterpret it
as another.

### Frame codec and transaction model

Continue using `write_message_to_buffer_()` for the common packet format. For a
complete outgoing packet, the bytes are:

```text
header[10] = dst, src, subnet, method, param1, param2,
             src_node_type, message_type, packet_number, payload_length
frame      = header[10] + payload[payload_length] + crc[2]
```

The existing CRC routine, packet-number/version handling, and UART framing are
the source of truth. Add a packet builder test that checks each byte, including
CRC, rather than separately reimplementing those rules in primary mode.

Represent each transaction as a bounded queue item:

```cpp
struct PendingTx {
  MessageType message_type;
  std::vector<uint8_t> payload;
  NodeAddress destination;
  Subnet subnet;
  SendMethod method;
  uint8_t param1;
  uint8_t param2;
  uint32_t not_before_ms;
  uint32_t deadline_ms;
  uint8_t retries;
  bool expects_response;
};
```

Response matching must include the expected response type, route/command, and
current role/session context. A response from a stale session must not clear a
current transaction. Coalesce only replaceable demand commands; never discard
address/session, node-list, or R2R control messages.

### Role state machine and scheduler pseudocode

The existing client path remains intact. Dispatch at the top-level loop and
reuse the common receive/parser/serializer:

```text
setup():
  initialize UART, MAC, packet codec, timers
  if role == COORDINATOR_CLIENT:
    run existing client initialization
  else:
    clear all client-assigned address/session state
    session_id = generate_primary_session(profile.session_policy)
    local_address = profile.primary_address
    local_subnet = profile.primary_subnet
    local_type = THERMOSTAT
    state = PRIMARY_PROBE

loop():
  now = monotonic_millis()
  read_available_uart_bytes()
  assemble_complete_frames(); reject_bad_length_or_crc()
  dispatch_valid_frame_to_role_handler(frame, now)

  if role == COORDINATOR_CLIENT:
    client_loop(now)        // existing R2R client + 15s direct-poll fallback
  else:
    primary_loop(now)

  if tx_queue_not_empty() and bus_idle_for(profile.tx_guard_ms):
    frame = choose_highest_priority_eligible_frame(now)
    transmit_one_frame(frame)
```

Primary policy outline:

```text
primary_loop(now):
  switch state:
    PRIMARY_PROBE:
      observe for profile.conflict_window_ms
      if a valid competing coordinator/master is seen:
        state = CONFLICT; publish network_down; transmit nothing
      else if probe expires:
        enqueue profile.startup_frames in profile-defined order
        state = PRIMARY_STARTING

    PRIMARY_STARTING:
      handle only frames matching profile subnet/session rules
      update node_table on valid discovery/address/node-list exchanges
      if startup deadlines expire: retry bounded startup transaction
      if profile.required_peers are bound and node_list is accepted:
        state = PRIMARY_ACTIVE; publish network_up

    PRIMARY_ACTIVE:
      process node-list/R2R/address-confirmation events
      enqueue node-list/address maintenance only when profile deadlines expire
      enqueue status polls only in the permitted bus slot
      enqueue latest heat/cool/fan demands on change or before lease expiry

    CONFLICT or ERROR:
      cancel thermal demand, publish network_down, keep RX diagnostics active
      require explicit restart/reconnect policy before another master claim
```

Do not implement competing-master detection as “any packet on subnet 1”: valid
broadcasts, device-type requests, and coordinator frames are not all evidence
of a competing thermostat. Define the predicate from source address/type,
message type, CRC, subnet, and session, then unit-test it.

### R2R, address confirmation, and timing details

The client implementation currently tracks `last_r2r_time_`, sends queued work
after an incoming R2R response, enables direct polling after its fallback
timeout, and drops the session after network silence/confirmation timeouts. In
primary mode, implement the complementary policy from verified primary captures:

1. Which exact frame grants the furnace a transmit/R2R slot?
2. Does the furnace reply with `REQUEST_TO_RECEIVE_RESPONSE` (`0x00`) or with a
   response to a preceding node-list broadcast?
3. What payload/ACK bytes bind that slot to the current coordinator session?
4. What are the address-confirmation interval and lost-node-table recovery
   behavior?

The current code's known timer values include 100 ms minimum bus silence,
500 ms receive assembly timeout, 3 s request timeout, 15 s R2R fallback, 60 s
network silence monitoring, and 120 s address-confirmation timeout. The
pseudocode's 15 ms/35 ms/1.2 s values must not replace these until checked
against the PHY timing and verified board trace. Store timing per profile and
use monotonic wrap-safe elapsed-time comparisons.

### Demand path in primary mode

Keep `furnace_set_demand()` and `furnace_set_fan_demand()` as the public API.
They already validate percentages/durations and queue `SET_CONTROL_COMMAND`
messages for the furnace. Primary-mode work should change the transaction's
route/session/scheduler policy, not rewrite payload bytes. For a two-minute
lease:

```text
heat 0%  -> command 64 00, timer 20, demand 00  => 64 00 20 00
heat 34% -> command 64 00, timer 20, demand 44  => 64 00 20 44
fan 0%, manual mode 0 -> command 66 00, timer 20, mode 00, demand 00
```

The command-response ACK confirms packet handling only. Declare HVAC operation
successful only after status reports nonzero actual output/airflow (or another
board-confirmed operating indicator). Keep the safe behavior of sending zeros
on OFF, invalid hallway/return sensors, primary-mode loss, or a coordinator
conflict.

### Files and test additions

Implementation should be split into reviewable commits:

1. `role-config`: Python schema, C++ role/profile model, config wiring, and
   default-client regression tests.
2. `codec-tests`: fixed byte fixtures for discovery, address assignment,
   node-list, R2R, address confirmation, and demand packets. Include capture
   provenance and expected CRC.
3. `primary-startup`: startup probe, conflict detection, session/address
   ownership, and state-transition tests; do not enable demand yet.
4. `primary-scheduler`: node-table/R2R/confirmation scheduling, bounded retries,
   timeout recovery, and queue-priority tests.
5. `primary-demand`: wire the existing climate demand service to primary-mode
   transactions and add zero-demand/lease-expiry tests.
6. `hardware-validation`: run with no heat first, then low heat/fan demand;
   capture full RX/TX and confirm actual furnace output before enabling by
   default.

Before merging the hardware step, record the actual board's startup trace and
resolve the startup discovery choice, exact node-list payload, R2R grant
exchange, address assignment semantics, and whether subnet `0x01` is a
Goodman-specific profile. These are protocol inputs to implementation, not
values to guess in code.

### Header and payload encoding

The implementation's ten-byte header is written in this order:

| Index | Field | Meaning |
| --- | --- | --- |
| 0 | destination | `0x00` broadcast or `0xFF` coordinator/routing target |
| 1 | source | local network address |
| 2 | subnet | profile-specific subnet |
| 3 | send method | `0x00` direct, `0x01` control-command route, `0x02` node-type route, `0x03` node-ID route |
| 4 | send parameter 1 | route selector, e.g. target node type `0x02` |
| 5 | send parameter 2 | route detail; usually zero for type routing |
| 6 | source node type | e.g. thermostat `0x01` |
| 7 | message type | e.g. `0x03` set control command |
| 8 | packet number | protocol sequence/version bits |
| 9 | payload length | number of payload bytes |

The current diagnostic's combined `Params` display is `parameter1 << 8 |`
`parameter2`; therefore the logged `0x0200` means parameter 1 is `0x02` and
parameter 2 is `0x00`.

The code's MAC representation is eight bytes: on ESP32 it contains two leading
reserved bytes followed by the six-byte factory MAC. Session IDs are eight
bytes. The existing `SET_ADDRESS` receiver checks exactly those lengths and a
trailing write-confirm byte `0x01`. Any primary-profile assignment builder
must use the same representation and be validated against a complete capture.

Control payloads are already encoded by the current helpers as follows:

| Command | Payload after the two-byte command ID | Example |
| --- | --- | --- |
| Heat/cool/aux/dehumidify | duration byte, demand byte | two-minute zero heat: `64.00.20.00` |
| Fan | duration byte, mode byte, demand byte | two-minute manual zero fan: `66.00.20.00.00` |

The duration byte is `minutes << 4`; the final demand byte is
`round(percent * 2)`. Thus `0x20` is a two-minute lease, not demand. Keep this
encoding shared by both network roles.

### State transitions

Client role remains the existing sequence:

```text
CLIENT_WAIT_DISCOVERY
  -- matching NODE_DISCOVERY --> create session; send NODE_DISCOVERY_RESPONSE
CLIENT_WAIT_SET_ADDRESS
  -- matching MAC + session + write-confirm --> adopt assigned address/subnet
CLIENT_ACTIVE
  -- node list / R2R --> send one queued packet; await response
  -- lost confirmations / network timeout --> disconnect and restart join
```

Primary role must be separate and must not call the client `SET_ADDRESS` path
as if a coordinator assigned it. The following is an implementation outline;
the profile-specific startup and node-list frame construction remain blocked on
the validation items below.

```text
start_primary_mode():
  clear RX/TX queues and all previous network state
  initialize ESP32 MAC representation and generate a fresh 8-byte session ID
  load verified Goodman profile (thermostat type, primary subnet, local address)
  state = PRIMARY_PROBE
  start probe deadline

loop_primary_mode(now):
  read and validate all complete RX frames (length + CRC)
  if probe detects an existing primary controller:
    state = CONFLICT; publish network-down; do not transmit master frames
  if state == PRIMARY_PROBE and probe expires:
    enqueue the verified startup announcement; state = PRIMARY_STARTUP
  if state == PRIMARY_STARTUP:
    process discovery/address/node-table exchanges from the verified profile
    when required peers and node table are confirmed: state = PRIMARY_ACTIVE
  if state == PRIMARY_ACTIVE:
    service received requests and R2R windows according to primary role
    enqueue due node-list/address-confirmation frames
    enqueue due status/identification requests
    enqueue changed or lease-expiring demands (including zero values)
  transmit at most one frame when bus-idle, turnaround, arbitration, and
  response-wait conditions allow it
  on role timeout/conflict: stop demands and enter safe ERROR/CONFLICT state
```

Do not implement a blocking `process_incoming_packets(250ms)` loop inside
`loop()`. Integrate deadlines into the existing non-blocking scheduler so ESPHome
API, sensor, and watchdog processing continue while ComfortNet is waiting.

### Scheduler responsibilities

Refactor the packet queue behind role-specific policy methods instead of
duplicating `transmit_message_` and CRC code:

- `client_policy`: current coordinator discovery/address assignment, R2R
  response behavior, and direct-poll fallback.
- `primary_policy`: verified primary startup, coordinator/node-table behavior,
  R2R grants, address confirmations, and primary-side timeout handling.
- Shared transport: frame encoding/CRC, UART buffering, half-duplex direction,
  receive framing, logging, and a bounded transmit queue.
- Shared HVAC commands: validated MDI command IDs and payload encoding.

Each queued transmission should carry a deadline, expected reply type (if any),
retry policy, and role-specific routing metadata. Do not block the queue waiting
for replies: match responses by message type, source/destination, subnet, packet
number/session where applicable, and command ID before completing a transaction.
Keep menu polling lower priority than network maintenance, demand refresh, and
status requests.

### Primary-profile startup exchange to capture before coding

The user-provided draft has changed its startup procedure across revisions
(skip discovery versus send `0x79`) and supplies a proposed two-byte `0x14`
payload in one version and a 16-byte table in another. Before implementing this
part, collect a known-good primary thermostat trace on the same Goodman board
and record complete RX/TX frames for:

1. Initial discovery/announcement and any reply.
2. Coordinator identity and which side owns source address `0xFF`.
3. Session-ID creation, address assignment payload, and the primary-side
   response/confirmation.
4. Every `0x14` node-list frame: direction, subnet, payload length, exact bytes,
   cadence, and corresponding `0x94` response.
5. The message that grants the furnace an R2R slot and the furnace's response
   window/ACK rules.
6. Address-confirmation and coordinator-timeout behavior.

The current implementation parses `SET_NETWORK_NODE_LIST` payload bytes as
node types indexed by address. A subnet/address-pair list must not be substituted
unless the board trace proves that is the Goodman-specific format.

### Demand scheduler pseudocode

This part can reuse the current demand builder; it does not define primary
network ownership:

```text
on_climate_update(heat, cool, fan, aux):
  validate each percentage in [0, 100]
  store demands; mark demands_dirty

queue_due_demands(now):
  if not demands_dirty and all leases have sufficient remaining time: return
  for each allowed demand channel:
    duration = configured lease minutes (1..15)
    payload = [command_lo, command_hi, duration << 4, round(percent * 2)]
    enqueue SET_CONTROL_COMMAND routed to GAS_FURNACE using active role policy
  enqueue fan with the verified fan payload/mode layout
  clear demands_dirty only after queue insertion succeeds
```

In primary mode, routing must follow the validated primary profile; do not
reuse a client route merely by changing its subnet. At queue saturation, coalesce
superseded demand entries while preserving ordering for unrelated requests.

### Required test vectors

Packet-level tests should assert header bytes, payload length, and CRC for at
least these cases:

| Case | Expected payload bytes |
| --- | --- |
| Heat, 2-minute lease, 0% | `64 00 20 00` |
| Heat, 2-minute lease, 34% | `64 00 20 44` |
| Fan, 2-minute lease, manual mode 0%, if confirmed by board capture | `66 00 20 00 00` |
| Primary broadcast | destination `00`, source/profile address, profile subnet, verified message/payload |
| Furnace type route | coordinator destination `FF`, method `02`, parameter 1 `02`, parameter 2 `00`, verified source/subnet |

Also test: bad CRC rejection; truncated frames; mismatched session; address
conflict; coordinator conflict; missing R2R; expired demand lease; queue full;
restart with a new session; and fallback to client mode. Do not treat a command
ACK alone as success: acceptance requires a furnace status update showing
nonzero actual output/airflow and the menu leaving `NON COMM`.

## Acceptance criteria

1. Primary mode starts with the verified Goodman profile and does not silently
   fall back to the client-assigned subnet/address.
2. A second coordinator/controller is detected and causes a safe abort.
3. The furnace is present in the advertised node table and responds to the
   primary controller's valid R2R/request sequence.
4. Zero-demand commands are acknowledged without being interpreted as a
   nonzero heat/cool/fan demand.
5. The furnace leaves `STATUS NON COMM`, and measured actual output/airflow
   follows a deliberately small test demand.
6. The existing client mode remains buildable and functional as a fallback.
