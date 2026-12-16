#!/usr/bin/env python3
"""Guard the AT CIPSTART lifecycle and the AP-broadcast gate.

The Cip Rcv worker retires itself when its last socket/listener closes.  If
cip_task_started is not resynchronised, the next CIPSTART skips task creation,
waits 500 ms for an IPC pair that will never appear, and answers ERROR after
the TCP connection was already stored.  That was the first-TCP-connection
failure seen after provisioning.

The AP netcfg thread can also queue one final broadcast after the vif left
SoftAP. The neutral AT socket layer must drop it before spending an AT
transaction; the Tuya TKL adapter remains a thin mapping layer.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
VENDOR = ROOT.parent / "GD32" / "gd32_os" / "MSDK" / "vw553_at_gateway"
ATCMD_TCPIP = VENDOR / "atcmd" / "atcmd_tcpip.c"
ATCMD_TCPIP_H = VENDOR / "atcmd" / "atcmd_tcpip.h"
SOCKET_BACKEND = ROOT / "gd32h77x_os" / "components" / "at" / "at_socket.c"
AT_SESSION = ROOT / "gd32h77x_os" / "components" / "at" / "at_session.c"
NETWORK_TKL = ROOT / "tuyaos" / "tuyaos_adapter" / "src" / "system" / "tkl_network.c"
WIFI_TKL = ROOT / "tuyaos" / "tuyaos_adapter" / "src" / "driver" / "tkl_wifi.c"
AT_DEVICE = ROOT / "gd32h77x_os" / "components" / "at" / "at_device.c"
MODULE_RESET = ROOT / "gd32h77x_os" / "components" / "at" / "at_module_reset.c"

STALE_FLAG = 'if ((cip_task_started == 0) || (!sys_task_exist((const uint8_t *)"Cip Rcv")))'


def main() -> int:
    failures: list[str] = []
    for path in (ATCMD_TCPIP, ATCMD_TCPIP_H):
        if not path.is_file():
            print(f"missing {path}", file=sys.stderr)
            return 1

    atcmd_tcpip = ATCMD_TCPIP.read_text(errors="replace")
    atcmd_tcpip_h = ATCMD_TCPIP_H.read_text(errors="replace")

    resync_count = atcmd_tcpip.count(STALE_FLAG)
    if resync_count < 3:
        failures.append(
            f"expected the stale-task resync in client and both server paths, found {resync_count}")
    if atcmd_tcpip.count("cip_client_abort(con_id);") < 2:
        failures.append("CIPSTART must release the stored client on task/IPC failure")
    if "Publish the retirement only after the IPC resources are gone." not in atcmd_tcpip:
        failures.append("Cip Rcv Exit must clear cip_task_started")
    if not re.search(r"Publish the retirement[^\n]*\n(?:[^\n]*\n){0,4}\s*cip_task_started = 0;",
                     atcmd_tcpip):
        failures.append("cip_task_started is not cleared in the Cip Rcv Exit path")

    bare_flag = re.compile(r"^\s*if \(cip_task_started == 0\) \{\s*$", re.MULTILINE)
    if bare_flag.search(atcmd_tcpip):
        failures.append("bare cip_task_started check reintroduced")

    backend = SOCKET_BACKEND.read_text(errors="replace")
    if "at_device_reset_and_recover()" in backend:
        failures.append("H77 CIPSTART failure still hard-resets VW553")
    if "STREAM_TX_CHUNK_SIZE 4096U" not in backend:
        failures.append("stream CIPSEND chunks do not use the VW553 4096-byte limit")
    if "mark_stream_send_failed" not in backend:
        failures.append("terminal CIPSEND failure does not invalidate the logical socket")
    if "session recovery required" not in backend or "quarantined the session" not in backend:
        failures.append("CIPSTART timeout does not hand ownership back to session recovery")
    if "listener stop deferred" not in backend:
        failures.append("H77 leaks a listener slot when its stop AT times out")
    if "ap_listener_invalid" not in backend or "AP vif switch invalidated" not in backend:
        failures.append("H77 does not release AP listeners locally on the vif switch")

    session = AT_SESSION.read_text(errors="replace")
    if "command_timeout_is_connection_level" in session:
        failures.append("AT timeout is still treated as a recoverable per-socket event")
    if "transaction still owns slot" not in session:
        failures.append("AT session does not enforce single-request ownership")
    if "AT caller wait expired" not in session or "AT_TXN_QUIESCE_TIMEOUT_MS" not in session:
        failures.append("AT caller timeout does not wait for transaction quiescence")
    if "set_poison(result == AT_RESULT_TIMEOUT" not in session:
        failures.append("AT command timeout does not quarantine unknown terminal state")
    if "#define SEND_BUSY_DEADLINE_MS 10000U" not in backend:
        failures.append("H77 lacks a bounded SEND BUSY fallback deadline")

    if "s_ap_teardown" not in backend or "peer == UINT32_MAX" not in backend:
        failures.append("AT socket does not gate AP-teardown broadcasts")

    tkl = NETWORK_TKL.read_text(errors="replace")
    if "at_socket_ap_teardown_active()" in tkl:
        failures.append("TKL must not own neutral AP broadcast policy")

    wifi_tkl = WIFI_TKL.read_text(errors="replace")
    if "at_device_reset();" in wifi_tkl:
        failures.append("tkl_wifi_init still hard-resets the AT module")
    if re.search(r"for \(unsigned attempt = 0U; attempt < 20U; \+\+attempt\)", wifi_tkl):
        failures.append("tkl_wifi_init still masks startup communication failures with retries")
    if "at_socket_ap_listeners_invalidate(true)" not in wifi_tkl:
        failures.append("tkl_wifi does not invalidate AP listeners when leaving SoftAP")
    if "ap start: leaving station" not in wifi_tkl:
        failures.append("tkl_wifi_start_ap does not disconnect STA before CWSAP_CUR")
    if "at_socket_wifi_join_set(true)" not in wifi_tkl:
        failures.append("tkl_wifi does not gate AT traffic during CWJAP")
    if "!s_wifi_join_active" not in wifi_tkl:
        failures.append("Wi-Fi status poll is not gated during CWJAP")
    if backend.count("if (s_wifi_join_active)") < 4:
        failures.append("socket backend is missing join gates for DNS/connect/send/listener")

    device = AT_DEVICE.read_text(errors="replace")
    reset_sequence = MODULE_RESET.read_text(errors="replace")
    if 'at_session_transact("AT+RST"' not in device:
        failures.append("H77 does not request AT soft reset with AT+RST")
    if "AT_MODULE_RESET_STARTUP" not in device or "AT_MODULE_RESET_SOFT_FIRST" not in device:
        failures.append("H77 recovery does not prefer soft reset before hardware reset")
    if "request = !s_module_reset_active;" not in device:
        failures.append("READY/fault notifications can recursively trigger module reset")
    if "hardware_reset_path(ops, context, ready_timeout_ms, result)" not in reset_sequence:
        failures.append("module reset has no hardware fallback path")
    if "for (" in reset_sequence:
        failures.append("module reset orchestration reintroduced an implicit retry loop")

    if "at_cip_stop_all_listeners" not in atcmd_tcpip:
        failures.append("AT stack does not close AP listeners on the STA switch")
    if re.search(r"if \(\(cip_info\.cli\[index\]\.fd >= 0\).*CIP_ROLE_SERVER", atcmd_tcpip):
        failures.append("client TX errors are still hidden from the host close-event path")
    if 'cip_info_cli_free_reason(idx, "TX_ERROR")' not in atcmd_tcpip:
        failures.append("TCP TX_ERROR does not emit a close event")
    if "#define CIP_TX_SEND_QUANTUM           1024U" not in atcmd_tcpip:
        failures.append("VW553 TX queue does not use bounded lwIP send quanta")
    if "length > CIP_TX_SEND_QUANTUM ? CIP_TX_SEND_QUANTUM : length" not in atcmd_tcpip:
        failures.append("VW553 nonblocking TCP send still submits whole 4 KiB frames")
    if "#define CIP_TX_STALL_TIMEOUT_MS       GATEWAY_TX_IDLE_MS" not in atcmd_tcpip:
        failures.append("VW553 lacks a bounded no-progress TX watchdog")
    if "TXQ_STALL" not in atcmd_tcpip:
        failures.append("VW553 does not report a terminal TX stall")
    if not re.search(r"#define MAX_SERVER_NUM\s+4\b", atcmd_tcpip_h):
        failures.append("AT server slots were not widened for the AP->LAN overlap")
    if "struct timeval tv = {12, 0};" not in atcmd_tcpip:
        failures.append("AT CIPSTART connect timeout is not 12 s")
    recvdata = atcmd_tcpip[atcmd_tcpip.find("void at_cip_recvdata"):]
    transient_start = recvdata.find("bool transient =")
    transient = recvdata[transient_start:recvdata.find(";", transient_start) + 1]
    if "ENOTCONN" in transient or "recv_sz == 0" in transient:
        failures.append("CIPRECVDATA hides disconnected/EOF sockets as transient")
    if "cip_info.cli[idx].type == CIP_TYPE_UDP" not in recvdata:
        failures.append("CIPRECVDATA lacks the UDP zero-length datagram exception")
    if 'cip_info_cli_free_reason(idx, recv_sz == 0 ? "REMOTE_EOF" : "REMOTE_ERROR");' not in recvdata:
        failures.append("terminal CIPRECVDATA errors do not retire the socket")
    if "Keep the receive worker alive across ordinary socket close/reopen" not in atcmd_tcpip:
        failures.append("Cip Rcv is torn down after every last-socket close")
    close_body = atcmd_tcpip[atcmd_tcpip.find("void at_cip_close(int argc"):]
    close_body = close_body[:close_body.find("void at_cip_status(int argc")]
    if close_body.count("at_cip_close_all();") > 3:
        failures.append("CIPMUX close still falls back to stopping the shared worker")
    if "cip_info.cli[con_id].stop_flag = 1;" not in close_body:
        failures.append("CIPMUX single-socket close does not use stop_flag")

    if failures:
        for failure in failures:
            print(f"FAIL: {failure}", file=sys.stderr)
        return 1
    print("AT CIP lifecycle and AP broadcast gate checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
