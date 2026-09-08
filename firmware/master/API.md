# ESP32 Master — REST API v1

Base URL: `http://<device-ip>/api/v1` (default host `192.168.0.20`)

Requests and responses are JSON. Errors are
[RFC 9457](https://www.rfc-editor.org/rfc/rfc9457) problem details, sent as
`application/problem+json`. JSON API responses carry `Cache-Control: no-store`;
`POST /upload` and the static dashboard files do not.

**There is no authentication.** Anyone who can reach the device can reconfigure
its network settings and send commands to every slave. Put it on a network where
that is acceptable.

Every identifier in the examples is synthetic: a test-network IMSI (MCC `001`),
an Ofcom fiction-range number, and Luhn-valid placeholder IMEI/ICCID digits.

---

## Conventions

| | |
|---|---|
| Collections | plural nouns: `/slaves`, `/cards` |
| A slave | `/slaves/{addr}`, where `addr` is its RS-485 address, 1–16 |
| Field names | `snake_case`, units in the name where they are not obvious (`uptime_seconds`) |
| Booleans | real JSON booleans, never `1`/`0` or `"ok"`/`"fail"` |
| Success | the status code carries it; response bodies contain no `"ok": true` |
| Idempotence | `PUT` replaces and may be retried safely; `POST` may not |

### Status codes

| Code | When |
|---|---|
| `200 OK` | the request succeeded and there is a body |
| `202 Accepted` | stored, but not in effect until the reboot that follows |
| `204 No Content` | the request succeeded and there is nothing to return |
| `400 Bad Request` | malformed body, missing field, value out of range |
| `404 Not Found` | no such address, sub-resource or route |
| `500 Internal Server Error` | the device failed at something of its own |
| `502 Bad Gateway` | **the slave answered and rejected the command** |
| `503 Service Unavailable` | the command pool was full; nothing reached the bus. Retryable |
| `504 Gateway Timeout` | **the slave never answered** |

502, 503 and 504 describe the RS-485 bus, not HTTP: 502 means the board is
alive and refused, 504 means it is unreachable.

Every endpoint under `/slaves/{addr}` that reaches the bus can return `404`
`slave_not_active`, `502`, `503` and `504`. The **Errors** line on an endpoint
lists only what it adds to that set.

### Error body

```json
{
  "type": "about:blank",
  "title": "Gateway Timeout",
  "status": 504,
  "detail": "Slave 3 did not answer.",
  "code": "slave_no_response",
  "instance": "/api/v1/slaves/3/sms"
}
```

Branch on `code`, never on `detail` — `detail` is prose and may be reworded.

| `code` | Status | Meaning |
|---|---|---|
| `invalid_json` | 400 | the body is not valid JSON |
| `missing_field` | 400 | a required field is absent or empty |
| `invalid_slot` | 400 | `slot` is outside 1–32 |
| `invalid_index` | 400 | the message index is not a positive integer |
| `invalid_ip_format` | 400 | an address field is not a dotted quad |
| `not_an_at_command` | 400 | `POST /at` was given something that does not start with `AT` |
| `invalid_number` | 400 | `number` is not digits with an optional single leading `+`, or is over 19 characters |
| `ambiguous_delete` | 400 | `DELETE .../sms` was given a query string; the index belongs in the path |
| `command_too_long` | 400 | the command does not fit one RS-485 frame; nothing was sent |
| `text_too_long` | 400 | the SMS body is over 226 characters; an empty one is `missing_field` |
| `unusable_network` | 400 | the address, mask and gateway do not form a usable configuration |
| `slave_not_active` | 404 | the address is in range but no slave is answering there |
| `unknown_endpoint` | 404 | no route matches, including a path with a segment the route does not take |
| `config_write_failed` | 500 | the network config could not be written to flash |
| `slave_refused` | 502 | the slave answered and rejected the command |
| `gateway_busy` | 503 | no command slot was free |
| `out_of_memory` | 503 | the gateway could not allocate a buffer for the reply |
| `slave_no_response` | 504 | the slave did not answer |

---

## Device

### `GET /api/v1/system`

```json
{
  "firmware_version": "1.0.0",
  "chip_model": "ESP32",
  "cpu_freq_mhz": 240,
  "flash_size_bytes": 4194304,
  "sketch_size_bytes": 1048576,
  "heap_free_bytes": 245000,
  "heap_total_bytes": 327680,
  "uptime_seconds": 3600,
  "ip_address": "192.168.0.20"
}
```

### `GET /api/v1/network`

```json
{
  "ip_address": "192.168.0.20",
  "gateway": "192.168.0.1",
  "subnet_mask": "255.255.255.0",
  "dns1": "8.8.8.8",
  "dns2": "8.8.4.4"
}
```

### `PUT /api/v1/network`

Replaces the stored configuration and reboots.

```json
{
  "ip_address": "192.168.0.20",
  "gateway": "192.168.0.1",
  "subnet_mask": "255.255.255.0",
  "dns1": "8.8.8.8",
  "dns2": "8.8.4.4"
}
```

| Field | Required | Notes |
|---|---|---|
| `ip_address`, `gateway`, `subnet_mask` | yes | dotted quad |
| `dns1`, `dns2` | no | an absent key keeps the current value; the compiled-in defaults are `8.8.8.8` / `8.8.4.4` |

**`202 Accepted`**

```json
{ "ip_address": "192.168.0.20", "rebooting": true }
```

The reboot follows ~500 ms later, so this connection drops. Reconnect at the new
address rather than waiting for anything further on this one.

Errors: `400` `invalid_json` · `missing_field` · `invalid_ip_format` ·
`unusable_network`, `500` `config_write_failed`.

---

## Slaves

### `GET /api/v1/slaves`

Every active slave, from the cache the auto-poll maintains. **No bus traffic.**

```json
{
  "slaves": [
    {
      "address": 1,
      "online": true,
      "modem_online": true,
      "sim_present": true,
      "network_registered": true,
      "signal": 13,
      "slot": 1,
      "operator_name": "Example Telecom"
    }
  ]
}
```

### `GET /api/v1/cards`

The occupied SIM slots of every active slave, in one request. Reads each slave's
cached mask (`getcards`); it does **not** scan.

`reachable` is per slave, so a board that failed to answer is not reported as
having no cards.

```json
{
  "slaves": [
    { "address": 1, "reachable": true,  "occupied_slots": [1, 3, 5] },
    { "address": 2, "reachable": false, "occupied_slots": [] }
  ]
}
```

### `GET /api/v1/slaves/{addr}`

The cached state of one slave. Same object as an entry of `/slaves`. No bus
traffic.

Errors: `404` `slave_not_active`.

### `GET /api/v1/slaves/{addr}/ping`

Probes the slave over RS-485 and returns the refreshed summary — the same object
as `/slaves/{addr}`.

### `GET /api/v1/slaves/{addr}/modem`

A full live read of the modem and the SIM in the active slot.

```json
{
  "address": 3,
  "slot": 5,
  "status": "READY",
  "signal": 22,
  "sim_present": true,
  "sim_locked": false,
  "imei": "350000000000006",
  "iccid": "89001012345678901239",
  "imsi": "001010123456789",
  "phone_number": "+447700900123",
  "operator_name": "Example Telecom"
}
```

---

## SIM slot

### `GET /api/v1/slaves/{addr}/slot`

```json
{ "slot": 17 }
```

### `PUT /api/v1/slaves/{addr}/slot`

Switches the active slot. The modem restarts.

```json
{ "slot": 17 }
```

`slot` is 1–32. **`200 OK`** returns the new state:

```json
{ "slot": 17 }
```

Errors: `400` `invalid_json` · `invalid_slot`.

---

## Cards

### `GET /api/v1/slaves/{addr}/cards`

The slave's cached mask of occupied slots. **No side effects** — it does not
touch the MUX and does not disturb the active SIM session.

```json
{ "occupied_slots": [1, 3, 5] }
```

### `POST /api/v1/slaves/{addr}/cards`

Re-derives the mask (`scancard`). Returns the same shape. The gateway waits up
to 10 s for the reply; the sweep on the board itself is well under a millisecond.

> ⚠️ The scan sweeps the shared MUX address lines and cuts the active SIM for
> ~1 ms, which can drop a call in progress. Operator-triggered only, never on a
> timer.

---

## Messages

### `GET /api/v1/slaves/{addr}/sms`

```json
{
  "truncated": false,
  "messages": [
    {
      "from": "+447700900123",
      "timestamp": "25/01/15,10:30:00+08",
      "text": "Hello"
    }
  ]
}
```

`timestamp` is the modem's own format, `yy/MM/dd,HH:mm:ss±zz`, passed through
unaltered. It is not ISO 8601.

`truncated: true` means the list is short: once the SIM fills up, the modem's
`+CMGL` reply no longer fits the slave's buffer. Nothing is deleted on read —
clear the SIM with `DELETE` below.

### `POST /api/v1/slaves/{addr}/sms`

```json
{ "number": "+447700900123", "text": "Hello" }
```

Both fields are required and must be non-empty.

**`204 No Content`** on success.

`number` must be digits with at most one leading `+`, and at most 19 characters.
The wire command is `sms:<number>:<text>`, so a `:` in the number would move the
split and send a different message to a different number.

`text` must be 1 to 226 characters — what one RS-485 frame leaves after the
longest accepted number and the frame header. The limit is fixed, not dependent
on the number's length. Longer text is refused, never truncated and sent.

Errors: `400` `invalid_json` · `missing_field` · `invalid_number` · `text_too_long`.

### `DELETE /api/v1/slaves/{addr}/sms`

Deletes every message on the SIM.

### `DELETE /api/v1/slaves/{addr}/sms/{index}`

Deletes one message. `index` is the modem's 1-based record number.

**`204 No Content`** on success for both.

> Deleting every message can take ~12 s; the modem holds the bus throughout.

A query string on the collection form is refused with `ambiguous_delete`:
`DELETE .../sms?index=3` aims at one message, and the index belongs in the
path.

Errors: `400` `invalid_index` · `ambiguous_delete`.

---

## Commands

### `POST /api/v1/slaves/{addr}/at`

Runs an AT command on the modem. **AT commands only** — the value must start
with `AT`, case-insensitive.

```json
{ "command": "AT+CSQ" }
```

```json
{ "response": "+CSQ: 13,0\r\nOK" }
```

A command that does not fit one RS-485 frame is refused with `command_too_long`
and nothing is sent — never truncated, since a cut AT command is often still a
valid, different one.

Errors: `400` `invalid_json` · `missing_field` · `not_an_at_command` · `command_too_long`.

### `POST /api/v1/slaves/{addr}/command`

Runs a command on the slave firmware itself, not on the modem. Same body and
response shape as `/at`.

> ⚠️ **This is the unrestricted surface.** It includes `reset:eeprom`, which
> wipes the slot table and the IMEI cache, and `setaddr:N`, which changes the
> board's RS-485 address.

Errors: `400` `invalid_json` · `missing_field` · `command_too_long`.

### `POST /api/v1/slaves/{addr}/reset`

Resets the modem. **`204 No Content`** on success.

### `GET /api/v1/slaves/{addr}/log`

The slave's log ring.

```json
{ "log": "AT+CSQ\n+CSQ: 13,0\nOK\n..." }
```

---

## File upload

### `POST /upload`

`multipart/form-data`. Uploads a file to LittleFS.

Any directory component in the filename is discarded; the file lands in the
filesystem root. **`204 No Content`** on success.
