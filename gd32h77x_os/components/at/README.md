# AT component

The AT component is split by function rather than by module or consumer:

```text
at/
├── at_transport.*          transport contract
├── at_uart_transport.*     current UART byte channel
├── at_client.*             AT transaction client
├── at_parser.*             response/URC parser
├── at_event_queue.*        bounded event queue
├── at_session.*            transport-independent session
├── at_device.*             device fanout and reset hooks
├── at_module_reset.*       soft-first reset policy
├── at_profile.*            capability/profile policy
├── at_commands.h           isolated wire strings and formats
└── at_socket.*             generic AT socket semantics
```

Dependency direction:

```text
TuyaOpen TKL/TAL -> tuyaos_adapter -> at_socket
```

The AT component must not include or reference TuyaOpen/TKL/TAL headers, types,
error codes or functions. `at_socket` owns platform-neutral socket semantics;
`tuyaos/tuyaos_adapter/src/system/tkl_network.c` translates those semantics into
TKL return values and Tuya types.

`at_transport.h` is the only transport interface used by the session. UART is
the current implementation; SPI can be added as another transport without
changing the client, parser, session or socket layers. Code, files and APIs use
functional names such as `client`, `parser`, `socket`, `session` and
`uart_transport`; they do not identify a module, board or integration consumer.

## Transaction ownership

Each request has one response policy selected when the command begins:

- `AT_RESPONSE_ANY`: a bare `OK` is the complete response.
- `AT_RESPONSE_PREFIX`: a command-specific result prefix must arrive first.
- `AT_RESPONSE_CON_ID`: CIPSTART must report the expected connection id.
- `AT_RESPONSE_CLOSE`: CIPCLOSE must report the expected close result.
- `AT_RESPONSE_SEND_RESULT`: CIPSEND must report `SEND OK` or `SEND BUSY`.

For blocking TCP writes, all chunks and retries in one socket send share
the caller timeout, capped at 10 seconds. The default is 6 seconds.
Each CIPSEND RPC is limited to 3 seconds or the remaining budget, whichever
is shorter. A zero timeout permits one RPC without retry. Nonblocking calls
return EAGAIN on SEND BUSY. SEND OK confirms queue admission, not remote
TCP acknowledgement. A partial write returns the number of bytes admitted.
Callers making multiple socket sends must track their overall deadline.

Lines arriving after the previous terminal result are never captured into the
next request. The session also requires a short RX-quiet window before sending
a new command, so a late close URC and its trailing `OK` can be drained first.
This keeps URC dispatch, response capture, and command ownership separate even
when the module delivers a response across multiple SPI/UART frames.

SPI diagnostics separate invalid frames during the startup/resynchronization
window from invalid frames after that window. Use
`invalid_established_frame_count` for the steady-state bad-frame rate; startup
header failures are expected while the peer is booting and must not be mixed
into the runtime error rate.

## Validated baseline (2026-12-11)

- `net_multi`: 54/54 checks passed with no new established invalid frames.
- TuyaOpen HTTP 5-round run: 5/5 upload and 5/5 download passed.
- HTTP run SPI delta: 51,000 valid frames, 2 established invalid frames
  (`0.0039%`), no transport poison.
- AT response serialization, URC dispatch and delayed-close cleanup remained
  stable; ready timeout counters stayed at zero.

Treat this as the regression baseline. Reopen the AT/SPI transaction policy
only if a longer run produces poison, serialization errors, or a materially
higher established invalid-frame rate.
