Here is a clean, structured changelog summary ready for your CHANGELOG.md or git commit history:

Changelog: Primary Thermostat / Coordinator Mode (ClimateTalk 2.0 / Goodman ComfortNet)


Summary

Implemented and stabilized standalone Primary System Controller / Thermostat (Subnet 0x01, Coordinator 0xFF, Thermostat 0x01) operation for Goodman/Daikin ClimateTalk 2.0 furnaces (PCBKF202 / GMVM97) without an external OEM thermostat on the bus.

Protocol & Handshake Fixes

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

Bus Timing & Polling Cadence Tuning

• PRIMARY_RESPONSE_TIMEOUT_MS: Increased to 3000 ms to accommodate Device-Type routed 0x83 turnaround latency (~1.1–2.7s) without triggering false retries or bus collisions.
• PRIMARY_DEMAND_INTERVAL_MS: Adjusted to 5000 ms (paired with 0x20 2-minute demand hold duration).
• PRIMARY_STATUS_INTERVAL_MS: Adjusted to 10000 ms.
• GOODMAN_MENU_POLL_INTERVAL: Adjusted to 15000 ms.

Verification

• Confirmed clean startup/rebind, 0x8E identification (Goodman 0x0014, GMVM971005CNAA / PCBKF202), 9-page Goodman user-menu (0xC1) polling, continuous 100% heat demand retention, burner ignition (80% → 35% modulation), and blower ramp-up (320 → 639 ft³/min) with zero packet retries or timeouts.
