# Polling menu-derived ComfortNet values

This note maps the latest read-only GET_USER_MENU captures to values that can be added to routine polling. It is an implementation plan, not a claim that every displayed value is a live sensor. The scan is incomplete, so treat unobserved selectors and interpretations as unknown.

## Polling implementation approach

The existing [`get_user_menu()`](../components/comfortnet/comfortnet.cpp:365) path queues a six-byte request: menu file, main selector, sub selector, offset low byte, offset high byte, and maximum return length. Existing scheduled polling in [`queue_next_poll_()`](../components/comfortnet/comfortnet.cpp:616) handles GET_STATUS and GET_SENSOR_DATA, not GET_USER_MENU. The Goodman-specific implementation now runs a separate, paced read-only queue after manufacturer ID 0x0014 is observed, rather than mixing menu packets into the MDI datapoint decoder.

Recommended behavior:

1. Define a small table of menu selectors to poll, with a semantic key, expected value type, and interval.
2. Permit only one outstanding menu request. Let ordinary queued ClimateTalk traffic take priority, then enqueue the next due menu selector.
3. Request offset 0 and use a maximum return length that fits the page; targeted polling currently requests 234 bytes so overview pages fit, while retaining paging support for longer responses.
4. Decode each response into typed values and publish those under new data keys. Keep the existing [`USER_MENU_RESPONSE`](../components/comfortnet/comfortnet.cpp:66) text value for raw/debug display; do not make consumers parse that whole string as routine telemetry.
5. Deduplicate identical selector/page results and do not create duplicate entities for content repeated at different selectors. Preserve unknown control bytes while decoding.
6. Keep this read-only. CLR's NO/YES choices describe the menu; polling must not send a Set User Menu request or change any furnace setting.

## Candidate selectors and values

All selectors below use menu file 1 unless a root-menu alias is noted. The selector is a request address, not a stable semantic ID guaranteed by the protocol.

| Purpose | Main / sub selectors | Captured content | Suggested published value(s) |
| --- | --- | --- | --- |
| Root headings | Main 0, sub 0. File 0/main 0/sub 0 returned the same payload in the capture. | CONFIG, DIAG, IDENT, SETUP, STATUS, NON COMM | `MENU_ROOT` as text; read on join or infrequently. Select one canonical address to avoid polling both aliases. |
| Diagnostic overview | Main 2, sub 0 | DIAG heading, all six fault labels and CLR options | Optional `FAULT_HISTORY_SUMMARY` text; use the individual slots below for structured data. |
| Fault history slots | Main 2, subs 1–6 | Slot 1: E3 / HI LIMIT OPEN; slots 2–4: B3 / MOTOR LIMITS; slot 5: E3 / HI LIMIT OPEN; slot 6: B3 / MOTOR LIMITS | `FAULT_HISTORY_1` … `FAULT_HISTORY_6` as text/code values, ideally separate code and description fields. These are menu fault-history entries, not proof that a fault is currently active. |
| Clear-fault choice page | Main 2, sub 7 | CLR with NO/YES options | Optional read-only `CLEAR_FAULTS_OPTIONS` text. Do not expose this as an actionable switch from the polling path. |
| Heating setup overview | Main 4, sub 0 | HT TRM 0%, HT ON 20, HT OFF 120, HT ADJ 2 | `HEAT_TRIM_PERCENT`, `HEAT_ON_DELAY`, `HEAT_OFF_DELAY`, `HEAT_ADJUSTMENT` |
| Individual heating setting pages | Main 4, subs 1–4 | Sub 1 HT TRM; sub 2 HT ON; sub 3 HT OFF; sub 4 HT ADJ | Same four typed values as the overview; avoid publishing a second set of entities. Poll these pages only if their response is needed to validate the overview decoder. |
| MODE and CFM pages | Main 2/subs 0x0F–0x10 and main 4/subs 0x05–0x06 | The captured values are zero/idle-style. The two selector pairs return duplicate content. | `OPERATING_MODE` as text and `AIRFLOW_CFM` as a number only after decoding the raw encodings. During validation, compare both address pairs; then poll one canonical source. |
| Non-communicating cooling overview | Main 6, sub 0 | NON COMM heading; selected values: CL KBTU 18, CL TRM 0%, CL PRFL A, CL ON 5, CL OFF 30; page ends with marker A7. | `COOLING_CAPACITY_KBTU`, `COOLING_TRIM_PERCENT`, `COOLING_PROFILE`, `COOLING_ON_DELAY`, `COOLING_OFF_DELAY`. One request can supply all five values. |
| Individual non-communicating cooling pages | Main 6, subs 1–5 | Sub 1 CL KBTU; sub 2 CL TRM (0% selected); sub 3 CL PRFL; sub 4 CL ON; sub 5 CL OFF. | Same values as the overview; use only if per-value response validation is needed, not as duplicate entities. |

The current capture showed these setup values: heat trim 0%, heat-on 20, heat-off 120, and heat adjustment 2. Those are observed selections, not defaults to write back to the furnace.

The latest NON COMM overview and individual pages are logged at [`menu.log`](../menu.log:27553), [`menu.log`](../menu.log:27561), [`menu.log`](../menu.log:27586), [`menu.log`](../menu.log:27593), [`menu.log`](../menu.log:27603), and [`menu.log`](../menu.log:27622). The overview includes the E8 selection markers; its decoded selections are 18 kBTU, 0% trim, profile A, 5-minute on delay, and 30-minute off delay.

## Identity fallback when join/config polling is empty

The normal ESPHome configuration already defines template text sensors for manufacturer ID, model number, serial number, and software version in [`comfortnet_furnace.yaml`](../comfortnet_furnace.yaml:211). If the standard join/configuration polling path leaves the model, serial, or software entities blank, the captured menu pages provide candidate read-only fallback locations:

| Identity value | GET_USER_MENU selector | Captured label/value | Confidence |
| --- | --- | --- | --- |
| Model number | File 1, main 1, sub 0x0B | MOD NUM; raw display value `0456789012345` | Selector/label observed; value is placeholder-looking and not a valid decoded model. |
| Serial number | File 1, main 1, sub 0x0C | SER NUM; raw display value `0456789012345` | Selector/label observed; value is placeholder-looking and not a valid decoded serial. |
| Software version | File 1, main 1, sub 0x0D | SOFTWARE; raw display value `0456789012345` | Selector/label observed; version is not decoded by this capture. |
| Manufacturer | No verified menu selector in this capture | The existing manufacturer-ID entity reports `0x0014`, mapped here to **Goodman**. | Use the standard manufacturer-ID source and display Goodman for `0x0014`; do not substitute MOD NUM. |

These menu selectors can be polled as a fallback only when the corresponding standard values are unavailable. Keep the output marked unavailable/unverified if the menu continues to return the repeated placeholder. The earlier [`somemenu.summary`](../somemenu.summary:7) records Goodman/Daikin, model GMVM971005CNAA, serial 0181003410, and software 1.07 from a different capture; treat those as historical comparison values, not values confirmed by the latest menu responses. The raw manufacturer-ID value is logged in [`menu.log`](../menu.log:46); identity-selector evidence is in [`menu.log`](../menu.log:8718), [`menu.log`](../menu.log:8728), and [`menu.log`](../menu.log:8747).

## Suggested cadence

| Poll group | Suggested cadence | Reason |
| --- | --- | --- |
| Root headings | On network join, then only on manual refresh or rare recheck | Menu structure changes less often than telemetry. |
| Fault history | Every 5–15 minutes, or on a user-requested refresh | This is history data and should not compete with fast control/status polling. |
| Heating configuration | On join and every 30–60 minutes, with optional manual refresh | Configuration values are unlikely to change frequently. |
| Non-communicating cooling configuration | On join and every 30–60 minutes, with optional manual refresh | The five settings are configuration values; poll the overview page once instead of each individual page. |
| MODE / CFM | Prefer the existing live-status datapoints if they are authoritative. If menu polling is required, start at 15–30 seconds and use one validated selector for each value. | Avoid duplicating or flooding telemetry. |

The current Goodman poll cycle contains nine selectors, separated by five seconds; a complete cycle takes approximately 45 seconds when responses arrive. It includes both static menu configuration and MODE/CFM. If bus load or stale telemetry becomes a concern, split static configuration from status and give them separate cadences.

Keep the queue serialized and rate-limited. Polling every selector in the current scan range is not appropriate for routine updates; the full sweep contains 5,376 combinations and the capture shows that many selectors return empty or duplicated content.

## Decoder and validation notes

- Preserve raw bytes alongside decoded values. Markers such as C2/E2, C2/E5, E0, E8, and C3 have observed formatting roles but are not fully specified.
- Decode E8 as a selected-option marker only after validating its placement against known values. Do not assume a marker alone identifies the selected value.
- Keep fault-history values distinct from active-fault state. Confirm active status with a live diagnostic/status source before publishing a binary alarm.
- The latest fault ordering differs from the earlier [`somemenu.summary`](../somemenu.summary:68): the current capture reports E3 in slots 1 and 5, and B3 in slots 2, 3, 4, and 6. Keep the new capture as the current observation while retaining the older note as historical context.
- Compare repeated addresses and values over multiple captures, including during active heating, before declaring MODE/CFM semantics or selector mappings stable.
