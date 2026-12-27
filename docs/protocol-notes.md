# Protocol notes

Authoritative, verified protocol facts for smply. **This file is the single
source of truth for wire behaviour.** Do not re-derive protocol details from
third-party clients; add findings here instead.

Verified on **2026-09-04** against Zephyr `main` and MCUboot `main`; sections 6
and 7 re-verified against the image-group implementation on **2026-09-05**;
sections 5 to 9 extended and in places **corrected by hardware** on
**2026-09-08** and **2026-09-09** — see S24 and S25 for the peer that
produced those facts, and §9 A18 to A24 for what it found. Where a §9 entry
carries a measurement, the device is the NUCLEO-WB55RG described in
`tests/hil/README.md` and the finding is dated in the entry. Sections 10 and 11
(statistics and settings, S47 to S55) were read from source on **2026-09-27**
and have **not** met a device: the bench peer builds neither group.

A note on what "verified" means per layer, because the two dates are not the
same kind of evidence: 2026-09-04/05 means *read from primary sources* —
Zephyr and MCUboot documentation and code, inventoried in §1. 2026-09-08/09
means *observed on a radio*. The bench found seven things the first kind had
missed (A18 to A24), every one of them contradicting something the simulated suite accepted, which
is the reason both dates are kept rather than the later one replacing the
earlier.

---

## 1. Specification inventory

| # | Document / source | Scope | Retrieved from |
| - | ----------------- | ----- | -------------- |
| S1 | `doc/services/device_mgmt/smp_protocol.rst` | SMP framing, header, group IDs, minimal response, SMP v1/v2 error shape | `zephyrproject-rtos/zephyr@main` |
| S2 | `doc/services/device_mgmt/smp_transport.rst` | BLE service/characteristic UUIDs, BLE fragmentation rule, UART/console and raw-UART framing | same |
| S3 | `doc/services/device_mgmt/smp_groups/smp_group_0.rst` | OS management group (echo, reset, mcumgr params, bootloader info) | same |
| S4 | `doc/services/device_mgmt/smp_groups/smp_group_1.rst` | Image management group (state, upload, erase, slot info) | same |
| S5 | `include/zephyr/mgmt/mcumgr/mgmt/mgmt_defines.h` | `mcumgr_op_t`, `mcumgr_group_t`, `mcumgr_err_t`, `MGMT_HDR_SIZE` | same |
| S6 | `include/zephyr/mgmt/mcumgr/grp/img_mgmt/img_mgmt.h` | `IMG_MGMT_ID_*`, `img_mgmt_err_code_t` | same |
| S7 | `include/zephyr/mgmt/mcumgr/grp/os_mgmt/os_mgmt.h` | `OS_MGMT_ID_*`, `os_mgmt_err_code_t` | same |
| S8 | `include/zephyr/mgmt/mcumgr/smp/smp.h` | `smp_mcumgr_version_t` | same |
| S9 | `subsys/mgmt/mcumgr/transport/include/mgmt/mcumgr/transport/smp_internal.h` | `struct smp_hdr` bitfield order | same |
| S10 | `subsys/mgmt/mcumgr/grp/img_mgmt/src/img_mgmt.c` | Server-side upload handler and response construction; also the erase and slot-info handlers, and `img_mgmt_translate_error_code()` | same (image handlers verified 2026-09-05) |
| S11 | `subsys/mgmt/mcumgr/grp/img_mgmt/src/zephyr_img_mgmt.c` | `img_mgmt_upload_inspect()` — offset/resume/validation rules | same |
| S13 | `subsys/mgmt/mcumgr/grp/os_mgmt/src/os_mgmt.c` | OS-group server handlers; echo, reset and mcumgr-params decoding and the handler registration table; `os_mgmt_bootloader_info()` and its mode mapping | same (verified 2026-09-05, and against tags `v3.5.0` and `v3.7.0`; bootloader info verified 2026-10-09 on `main`) |
| S12 | `docs/design.md` | MCUboot image format, TLVs, slots, swap types, trailer | `mcu-tools/mcuboot@main` |
| S14 | `subsys/mgmt/mcumgr/grp/img_mgmt/src/img_mgmt_state.c` | Image-state read and write handlers; the flag encoding and the set-state decode | `zephyrproject-rtos/zephyr@main` (verified 2026-09-05) |
| S15 | `subsys/mgmt/mcumgr/grp/img_mgmt/src/img_mgmt_util.c` | `img_mgmt_ver_str()` -- the version string a device actually reports | same |
| S16 | `subsys/mgmt/mcumgr/grp/img_mgmt/include/mgmt/mcumgr/grp/img_mgmt/img_mgmt_priv.h` | `IMAGE_SHA_LEN` and `IMAGE_TLV_SHA` | same |
| S17 | `subsys/mgmt/mcumgr/smp/src/smp.c` | `smp_add_cmd_err()`, `smp_build_err_rsp()` and the v1 error translation path | same |
| S18 | `boot/bootutil/include/bootutil/image.h` | `struct image_header`, `struct image_tlv{,_info}`, `IMAGE_MAGIC`, `IMAGE_F_*`, the TLV type numbers | `mcu-tools/mcuboot@main` (verified 2026-09-05) |
| S19 | `boot/bootutil/src/tlv.c` | `bootutil_tlv_iter_begin()`/`_next()` -- the authoritative TLV area layout and bounds checks | same |
| S20 | `boot/bootutil/src/image_validate.c` | `allowed_unprot_tlvs` -- which TLVs may live in the unprotected area | same |
| S21 | `boot/bootutil/src/bootutil_public.c` | `boot_swap_tables`, `boot_swap_type_multi()` and `boot_set_next()` -- how a swap type is derived and changed | same (verified 2026-09-06) |
| S22 | `samples/subsys/mgmt/mcumgr/smp_svr/src/bluetooth.c` | The reference server's advertising data: which of the SMP service UUID and the device name go in the advertisement and which in the scan response | `zephyrproject-rtos/zephyr@main` (verified 2026-09-07) |
| S23 | `include/zephyr/mgmt/mcumgr/transport/smp_bt.h` | `SMP_BT_SVC_UUID_VAL` and `SMP_BT_CHR_UUID_VAL` -- the service and characteristic UUIDs at their definition | same |
| S24 | `zcbor/src/zcbor_encode.c` (`list_map_start_encode()`, `list_map_end_encode()`) | How the server's CBOR encoder opens a list or map: an **indefinite-length** header unless `ZCBOR_CANONICAL` is defined, in which case a definite header is written and patched at the end | `zephyrproject-rtos/zcbor@9164bd18` as imported by Zephyr `e71ff182` (verified 2026-09-08 on hardware) |
| S25 | `modules/zcbor/Kconfig`, `modules/zcbor/CMakeLists.txt` | `CONFIG_ZCBOR_CANONICAL` -- off by default, not selected by any MCUmgr option; it is what turns S24's indefinite-length containers into definite ones | `zephyrproject-rtos/zephyr@e71ff182` |
| S26 | `include/zephyr/mgmt/mcumgr/transport/serial.h` | `MCUMGR_SERIAL_HDR_PKT` (`0x0609`), `MCUMGR_SERIAL_HDR_FRAG` (`0x0414`) and `MCUMGR_SERIAL_MAX_FRAME` (127), at their definition | `zephyrproject-rtos/zephyr@main` (verified 2026-09-19 **from source**) |
| S27 | `subsys/mgmt/mcumgr/transport/src/serial_util.c` | `mcumgr_serial_tx_pkt()` and `mcumgr_serial_process_frag()` -- the whole console framing, both directions, including the frame-splitting arithmetic and what the receiver does with a line it does not recognise | same |
| S28 | `subsys/mgmt/mcumgr/transport/src/smp_shell.c` | `smp_shell_rx_bytes()`: how a console backend recognises a frame byte by byte and what terminates one | same |
| S29 | `include/zephyr/sys/crc.h` | `crc16_itu_t()` -- polynomial `0x1021`, **MSB-first, no input or output reflection**, seed supplied by the caller | same |
| S30 | `subsys/mgmt/mcumgr/transport/src/smp_uart.c`, `subsys/mgmt/mcumgr/transport/Kconfig.uart` | The UART SMP transport: each received line is handed to `mcumgr_serial_process_frag()` (S27) from a work item; `smp_uart_get_mtu()` returns `CONFIG_MCUMGR_TRANSPORT_UART_MTU` (default **256**) | `zephyrproject-rtos/zephyr@main` (verified 2026-09-25 **from source**) |
| S31 | `drivers/console/uart_mcumgr.c`, `drivers/console/Kconfig` | The UART driver under S30: a line longer than `CONFIG_UART_MCUMGR_RX_BUF_SIZE` (default **128**) is dropped up to its newline, and a line that arrives while all `CONFIG_UART_MCUMGR_RX_BUF_COUNT` (default **2**) buffers are held is dropped too | same |
| S32 | `subsys/mgmt/mcumgr/transport/Kconfig.shell` | `CONFIG_MCUMGR_TRANSPORT_SHELL_MTU` (default **256**); the shell transport selects the same `MCUMGR_TRANSPORT_SERIAL_HAS_SMP_OVER_CONSOLE` framing as S30 | same |
| S33 | `subsys/mgmt/mcumgr/transport/src/smp.c` | `smp_packet_alloc()`: every SMP packet, inbound on any transport, is a buffer from one pool of `CONFIG_MCUMGR_TRANSPORT_NETBUF_COUNT` buffers of `CONFIG_MCUMGR_TRANSPORT_NETBUF_SIZE` bytes, the same number that mcumgr params reports as `buf_size` (S13) | same |
| S34 | `lib/utils/base64.c` | `base64_decode()` returns `-ENOBUFS` and writes nothing when the decoded bytes do not fit the destination | same |
| S35 | `subsys/mgmt/mcumgr/grp/img_mgmt/src/img_mgmt_state.c` (multi-image paths) | `img_mgmt_state_read()` (two slots per image, `image = slot >> 1`, `slot = slot % 2`, `image` omitted when `CONFIG_MCUMGR_GRP_IMG_UPDATABLE_IMAGE_NUMBER == 1`, each image's active slot flagged `active`); `img_mgmt_state_write()` (a hash is found across all images; a hashless confirm targets `img_mgmt_active_slot(img_mgmt_active_image())`); `img_mgmt_set_next_boot_slot()` (the confirm-denial rules) | `zephyrproject-rtos/zephyr@main` (verified 2026-09-25 **from source**) |
| S36 | `subsys/mgmt/mcumgr/grp/img_mgmt/src/zephyr_img_mgmt.c`, `img_mgmt.c` (upload) | `img_mgmt_upload_inspect()` reads `image` only on a first packet and picks `img_mgmt_get_unused_slot_area_id(image)`; continuations use the stored area; `mcuboot_swap_type_multi(image)` per image | same |
| S37 | `boot/bootutil/include/bootutil/image.h`, `boot/bootutil/src/loader.c` | `IMAGE_TLV_DEPENDENCY` (`0x40`) and `struct image_dependency { image_id; pad; pad; image_min_version }`; `boot_verify_slot_dependency()` -- an unsatisfied dependency downgrades a TEST or PERM swap to NONE, and NONE to REVERT | `mcu-tools/mcuboot@main` (verified 2026-09-25 from source) |
| S38 | `nrfconnect/sdk-nrf`: `scripts/bootloader/generate_zip.py`, `cmake/sysbuild/zip.cmake` | The DFU package layout: a zip written with Python's default `ZIP_STORED`, and `manifest.json` with `format-version` (default 1), `time`, optional `name`, `files[]`; per file `file`, `size`, `modtime` and the sysbuild-supplied `image_index`, `slot_index_primary`/`_secondary`, `version_MCUBOOT`, `load_address`, `board`, `soc`, including an "extra images" path. Every sysbuild value arrives as `key=value` and **stays a string unless it starts with `0x`**, so `image_index` is `"1"` while `load_address` and the script's own `size` are numbers. A direct-XIP build lists **two files for one `image_index`** (one per slot, keyed `version_MCUBOOT+XIP`): alternatives, not a set to send | `nrfconnect/sdk-nrf@main` (read 2026-09-25). A **format** reference for the package reader, not a protocol source |
| S39 | `include/zephyr/mgmt/mcumgr/grp/img_mgmt/img_mgmt_callbacks.h`, `subsys/mgmt/mcumgr/grp/img_mgmt/src/img_mgmt_state.c` | `MGMT_EVT_OP_IMG_MGMT_DFU_CONFIRMED`, notified with `struct img_mgmt_image_confirmed { uint8_t image; }` after `img_mgmt_write_confirmed()` succeeds, both for a hashless confirm (image 0) and for a confirm by hash (`img_mgmt_slot_to_image(slot)`), under `CONFIG_MCUMGR_GRP_IMG_STATUS_HOOKS` | `zephyrproject-rtos/zephyr@main` (verified 2026-09-26 from source) |
| S40 | `boot/bootutil/include/bootutil/boot_hooks.h` | MCUboot's image-access hooks under `MCUBOOT_IMAGE_ACCESS_HOOKS`: `boot_read_image_header_hook`, `boot_image_check_hook`, `boot_perform_update_hook`, `boot_copy_region_post_hook` and others. Each can return `BOOT_HOOK_REGULAR` to fall through, or take over the step for an image | `mcu-tools/mcuboot@main` (verified 2026-09-26 from source) |
| S41 | `boot/bootutil/src/bootutil_loader.c`, `boot/bootutil/src/loader.c` | `boot_compare_version()` compares major, minor and revision, and the build number only under `MCUBOOT_VERSION_CMP_USE_BUILD_NUMBER`; `boot_verify_slot_dependency()` treats a dependency as satisfied when the depended-on image's version compares `>=` the minimum | `mcu-tools/mcuboot@main` (verified 2026-09-26 from source) |
| S42 | `boot/zephyr/main.c`, `boot/zephyr/io.c`, `boot/zephyr/Kconfig.serial_recovery` | Serial recovery entry: `io_detect_pin()` reads the GPIO aliased `mcuboot-button0` (`BOOT_SERIAL_ENTRANCE_GPIO`, held for `BOOT_SERIAL_DETECT_DELAY`, default 0 ms) **before** `boot_go()` runs; `BOOT_SERIAL_PIN_RESET` also enters recovery whenever the reset cause is the reset pin (`io_detect_pin_reset()`) | `mcu-tools/mcuboot@main` (verified 2026-09-26 from source) |
| S43 | `boot/zephyr/Kconfig.serial_recovery` (`MCUBOOT_SERIAL_DIRECT_IMAGE_UPLOAD`) | In serial recovery the upload's `image` names a **slot**: 0 = default (as 1), 1 = the primary slot of the first image, 2 = its secondary slot, 3 = image-2, 4 = image-3. Without the option every upload goes to the default, the primary slot | same |
| S44 | `boot/boot_serial/src/boot_serial.c` (`bs_set`), `boot/bootutil/src/bootutil_public.c` (`boot_set_pending_multi`) | With `BOOT_SERIAL_IMG_GRP_IMAGE_STATE`, serial recovery's set-state finds the image by hash (`BOOT_SERIAL_IMG_GRP_HASH`, default y; optional with one image), then calls `boot_set_pending_multi(image_index, confirm)`, which always opens `FLASH_AREA_IMAGE_SECONDARY`: *test* and *confirm* both schedule the **secondary** slot, so neither can confirm the image running in the primary slot | same |
| S45 | `boot/zephyr/serial_adapter.c` | Serial recovery uses the UART chosen as `zephyr,uart-mcumgr`, else `zephyr,console`, and never calls `uart_configure()`: baud rate and flow control are the devicetree node's | same |
| S47 | `doc/services/device_mgmt/smp_groups/smp_group_2.rst` | Statistics management group: group data (cmd 0) and list groups (cmd 1) | `zephyrproject-rtos/zephyr@main` (read 2026-09-27) |
| S48 | `include/zephyr/mgmt/mcumgr/grp/stat_mgmt/stat_mgmt.h` | `STAT_MGMT_ID_SHOW`/`_LIST`, `stat_mgmt_err_code_t` | same |
| S49 | `subsys/mgmt/mcumgr/grp/stat_mgmt/src/stat_mgmt.c` | Server handlers: request decode, name-length check, response encoding (`zcbor_uint32_put` for every value), the read-only handler table, `stat_mgmt_translate_error_code()` | same (verified 2026-09-27 **from source**) |
| S50 | `subsys/mgmt/mcumgr/grp/stat_mgmt/Kconfig` | `CONFIG_MCUMGR_GRP_STAT_MAX_NAME_LEN` (default 32): the request's name buffer and the cap on every name encoded | same |
| S51 | `doc/services/device_mgmt/smp_groups/smp_group_3.rst` | Settings management group: read/write (cmd 0), delete (1), commit (2), load/save (3) | same |
| S52 | `include/zephyr/mgmt/mcumgr/grp/settings_mgmt/settings_mgmt.h` | `SETTINGS_MGMT_ID_*`, `settings_mgmt_ret_code_t` | same |
| S53 | `subsys/mgmt/mcumgr/grp/settings_mgmt/src/settings_mgmt.c` | Server handlers for all six operations, the `max_size` capping, the access hook, the handler table, `settings_mgmt_translate_error_code()` | same (verified 2026-09-27 **from source**) |
| S54 | `subsys/mgmt/mcumgr/grp/settings_mgmt/Kconfig` | `CONFIG_MCUMGR_GRP_SETTINGS_NAME_LEN` and `_VALUE_LEN` (both default 32), stack or heap buffers, `CONFIG_MCUMGR_GRP_SETTINGS_ACCESS_HOOK` | same |
| S55 | `include/zephyr/settings/settings.h` | `SETTINGS_MAX_NAME_LEN` (64, from `SETTINGS_MAX_DIR_DEPTH` 8) and `SETTINGS_MAX_VAL_LEN` (256) | same |
| S46 | `include/zephyr/mgmt/mcumgr/mgmt/callbacks.h`, `subsys/mgmt/mcumgr/smp/src/smp.c` | `MGMT_EVT_OP_CMD_RECV`, `MGMT_EVT_OP_CMD_STATUS` and `MGMT_EVT_OP_CMD_DONE`, each with `struct mgmt_evt_op_cmd_arg { group; id; op / err / status }`, under `CONFIG_MCUMGR_SMP_COMMAND_STATUS_HOOKS`; `smp.c` notifies `CMD_DONE` once a command has been processed: a device can learn when a given command is done | `zephyrproject-rtos/zephyr@main` (verified 2026-09-26 from source) |
| S56 | `boot/bootutil/include/bootutil/boot_status.h` (`enum mcuboot_mode`), `boot/zephyr/Kconfig` (`MCUBOOT_DOWNGRADE_PREVENTION`) | MCUboot's ten mode values, 0 to 9 (§7); software downgrade prevention `depends on !BOOT_DIRECT_XIP` and enforces a greater version | `mcu-tools/mcuboot@main` (verified 2026-10-09 from source) |
| S57 | `subsys/mgmt/mcumgr/grp/os_mgmt/Kconfig` (`MCUMGR_GRP_OS_BOOTLOADER_INFO`, `_HOOK`), `modules/Kconfig.mcuboot` (`MCUBOOT_BOOTLOADER_NO_DOWNGRADE`) | The bootloader-information command is opt-in; `no-downgrade` is an application-side option the build sets by hand to mirror MCUboot's `MCUBOOT_DOWNGRADE_PREVENTION` | `zephyrproject-rtos/zephyr@main` (verified 2026-10-09 from source) |
| S58 | `nrfconnect/sdk-nrf`: `cmake/sysbuild/zip.cmake` (direct-XIP branches) | A plain direct-XIP package lists two files for one `image_index`, each with `slot` as a **global** slot index (`image × 2 + 0/1`, no +1 unlike `slot_index_primary`), its own `load_address` and `version_MCUBOOT+XIP`; a QSPI split-image build lists four (internal and external part per slot) | `nrfconnect/sdk-nrf@main` (read 2026-10-09). A **format** reference, as S38 |
| S59 | `subsys/mgmt/mcumgr/grp/os_mgmt/src/os_mgmt.c` (`os_mgmt_info`), `subsys/mgmt/mcumgr/grp/os_mgmt/Kconfig` (`MCUMGR_GRP_OS_INFO`, `_MAX_RESPONSE_SIZE`, `_CUSTOM_HOOKS`), `boards/Kconfig` (`BOARD`, `BOARD_TARGET`) | The OS information command (cmd 7), opt-in with no default; letter `i` prints `CONFIG_BOARD_TARGET`, the **board target**, not `CONFIG_BOARD` | `zephyrproject-rtos/zephyr@main` (read 2026-10-11 from source) |
| S60 | `nrfconnect/sdk-nrf`: `cmake/fw_zip.cmake`, `cmake/sysbuild/zip.cmake` (network-core branch), `scripts/bootloader/generate_zip.py` | The manifest's `board` is the image's `CONFIG_BOARD` (a **board name**) for the application image, but the network-core image's cache `BOARD` as supplied (usually a **board target**), merged over the shared keys per file | `nrfconnect/sdk-nrf@main` (read 2026-10-11). A **format** reference, as S38 |

Reference-only (behavioural comparison, **not** a source of protocol truth, and
never a source of copied code): `zephyrproject-rtos/mcumgr-client` (Go),
`nrfconnect/Android-nRF-Connect-Device-Manager`, `apache/mynewt-mcumgr`,
`NordicSemiconductor/IOS-nRF-Connect-Device-Manager`, `Finomnis/mcumgr-toolkit`,
`intercreate/smpclient`.

### Layer attribution

Every fact below is tagged with the layer it belongs to, so that it lands in the
right component:

* **[SMP]** — transport-independent framing/correlation. Lives in `src/smp/`.
* **[MGMT]** — management-group semantics. Lives in `src/groups/`.
* **[XPORT]** — transport-specific. Lives in `transports/`, never in the core.
* **[BOOT]** — MCUboot firmware/update semantics. Lives in `src/dfu/` + `src/image/`.

---

## 2. [SMP] Frame format

8-byte header (`MGMT_HDR_SIZE == 8`, S5), multi-byte fields **big-endian** (S1).

```
 byte 0   byte 1   byte 2   byte 3   byte 4   byte 5   byte 6   byte 7
+--------+--------+--------+--------+--------+--------+--------+--------+
|RRRVVOOO| flags  |    data length  |     group id    |  seq   |  cmd   |
+--------+--------+--------+--------+--------+--------+--------+--------+
```

Byte 0 bit layout, MSB→LSB (S1 diagram, confirmed by `struct smp_hdr` in S9):

| bits | field     | notes |
| ---- | --------- | ----- |
| 7..5 | `res`     | reserved, **must be 0** |
| 4..3 | `version` | `0b00` = SMP v1 (legacy), `0b01` = SMP v2 (group-scoped errors). `0b10`/`0b11` reserved. |
| 2..0 | `op`      | `mcumgr_op_t` |

| field | offset | size | notes |
| ----- | ------ | ---- | ----- |
| `flags` | 1 | 1 | no flags defined; **must be 0** |
| `length` | 2 | 2 | BE, length of payload **excluding** the 8-byte header |
| `group` | 4 | 2 | BE, `mcumgr_group_t` |
| `seq` | 6 | 1 | 8-bit, wraps; response must echo the request's value |
| `command` | 7 | 1 | command ID within group |

**Operations** (S5, `mcumgr_op_t`): `0` read, `1` read-response, `2` write,
`3` write-response.

**Endianness caveat (S1, verbatim):** *"The original specification states that SMP
should support receiving both the Little-endian and Big-endian frames but in
reality the MCUmgr library is hardcoded to always treat Network side as
Big-endian."* → smply encodes and decodes **big-endian only**. No heuristic
endian detection.

**Payload encoding:** CBOR for all groups `< 64`. Groups `≥ 64` may define their
own encoding — out of scope.

**Message boundary determination:** total message size is `8 + length`. Since the
header is fixed-size and the length field is in the first fragment, a byte stream
can always be resynchronised on message boundaries without transport framing
(S1, S2). This is what makes reassembly a *core* responsibility (ADR-0006).

### Management group IDs (S1, S5)

`0` OS · `1` Image · `2` Stat · `3` Settings · `4` Log (unused) · `5` Crash
(unused) · `6` Split (unused) · `7` Run (unused) · `8` FS · `9` Shell ·
`10` Enum · `11` Transport · `63` Zephyr basic · `64+` user-defined.

smply implements groups **0** to **3**: OS, image, statistics (§10) and
settings (§11). The rest are representable as opaque group IDs.

---

## 3. [SMP] Error reporting: v1 vs v2

This is the single most important version dependency.

**SMP v1** (`version = 0b00`) — error is a *flat, signed* `rc` in the response map:

```
{ "rc": (int), "rsn": (str, optional) }
```

`rc` is `mcumgr_err_t` (S5). Absent or `0` ⇒ success.

**SMP v2** (`version = 0b01`) — error is *group-scoped*:

```
{ "err": { "group": (uint), "rc": (uint) } }
```

Here `group` is a `mcumgr_group_t` and `rc` is that group's own error enum
(e.g. `img_mgmt_err_code_t`, S6). **`rc` values from different groups are not
comparable.**

**Critical (S1, verbatim):** *"For SMP version 2, errors relating to SMP itself
that are not group specific will still be returned as `rc` errors, SMP version 2
clients must therefore be able to handle both types of errors."*

⇒ smply always decodes **both** shapes on every response, regardless of the
version it requested. See `Error`/`MgmtError` in [`api.md`](api.md).

**Success shape:** an empty CBOR map. `rc`/`err` only appear on error. A response
that carries neither is a success.

**Version negotiation:** none exists. There is no capability query for SMP
version support. A v1-only server receiving a v2 request replies
`MGMT_ERR_UNSUPPORTED_TOO_NEW` (S5) — as a *v1* `rc`.
**Decision:** smply defaults to **SMP v1** requests (universally supported) and
exposes an opt-in v2 mode. Rationale in [ADR-0010](decisions/ADR-0010-request-correlation.md).

### `mcumgr_err_t` (S5) — SMP-level / v1 errors

| val | name | val | name |
| --- | ---- | --- | ---- |
| 0 | `EOK` | 8 | `ENOTSUP` |
| 1 | `EUNKNOWN` | 9 | `ECORRUPT` |
| 2 | `ENOMEM` | 10 | `EBUSY` |
| 3 | `EINVAL` | 11 | `EACCESSDENIED` |
| 4 | `ETIMEOUT` | 12 | `UNSUPPORTED_TOO_OLD` |
| 5 | `ENOENT` | 13 | `UNSUPPORTED_TOO_NEW` |
| 6 | `EBADSTATE` | 14 | `BRIDGED_CONNECTION_UNAVAILABLE` |
| 7 | `EMSGSIZE` | 256 | `EPERUSER` (user range base) |

### `img_mgmt_err_code_t` (S6) — group 1, SMP v2

`0` OK · `1` UNKNOWN · `2` FLASH_CONFIG_QUERY_FAIL · `3` NO_IMAGE ·
`4` NO_TLVS · `5` INVALID_TLV · `6` TLV_MULTIPLE_HASHES_FOUND ·
`7` TLV_INVALID_SIZE · `8` HASH_NOT_FOUND · `9` NO_FREE_SLOT ·
`10` FLASH_OPEN_FAILED · `11` FLASH_READ_FAILED · `12` FLASH_WRITE_FAILED ·
`13` FLASH_ERASE_FAILED · `14` INVALID_SLOT · `15` NO_FREE_MEMORY ·
`16` FLASH_CONTEXT_ALREADY_SET · `17` FLASH_CONTEXT_NOT_SET ·
`18` FLASH_AREA_DEVICE_NULL · `19` INVALID_PAGE_OFFSET · `20` INVALID_OFFSET ·
`21` INVALID_LENGTH · `22` INVALID_IMAGE_HEADER ·
`23` INVALID_IMAGE_HEADER_MAGIC · `24` INVALID_HASH ·
`25` INVALID_FLASH_ADDRESS · `26` VERSION_GET_FAILED ·
`27` CURRENT_VERSION_IS_NEWER · `28` IMAGE_ALREADY_PENDING ·
`29` INVALID_IMAGE_VECTOR_TABLE · `30` INVALID_IMAGE_TOO_LARGE ·
`31` INVALID_IMAGE_DATA_OVERRUN · `32` IMAGE_CONFIRMATION_DENIED ·
`33` IMAGE_SETTING_TEST_TO_ACTIVE_DENIED · `34` ACTIVE_SLOT_NOT_KNOWN

> ⚠ **Version dependency.** This enum is append-only but has grown across Zephyr
> releases. smply must map unknown values to a numeric-preserving "unknown
> group error" rather than failing to decode.

### `os_mgmt_err_code_t` (S7) — group 0, SMP v2

`0` OK · `1` UNKNOWN · `2` INVALID_FORMAT · `3` QUERY_YIELDS_NO_ANSWER ·
`4` RTC_NOT_SET · `5` RTC_COMMAND_FAILED · `6` QUERY_RESPONSE_VALUE_NOT_VALID ·
`7` HEAP_STATS_FETCH_FAILED

### `stat_mgmt_err_code_t` (S48) — group 2, SMP v2

`0` OK · `1` UNKNOWN · `2` INVALID_GROUP · `3` INVALID_STAT_NAME ·
`4` INVALID_STAT_SIZE · `5` WALK_ABORTED

An unknown group is reported as `3`, not `2` (A29). Over v1 with
`CONFIG_MCUMGR_SMP_SUPPORT_ORIGINAL_PROTOCOL`, `stat_mgmt_translate_error_code()`
(S49) maps `2` and `3` to `ENOENT`, `4` to `EINVAL`, and everything else to
`EUNKNOWN` (A34).

### `settings_mgmt_ret_code_t` (S52) — group 3, SMP v2

`0` OK · `1` UNKNOWN · `2` KEY_TOO_LONG · `3` KEY_NOT_FOUND ·
`4` READ_NOT_SUPPORTED · `5` ROOT_KEY_NOT_FOUND · `6` WRITE_NOT_SUPPORTED ·
`7` DELETE_NOT_SUPPORTED · `8` SAVE_NOT_SUPPORTED ·
`9` SAVE_FAILED_VALUE_TOO_LONG_TO_READ

Over v1 with `CONFIG_MCUMGR_SMP_SUPPORT_ORIGINAL_PROTOCOL`,
`settings_mgmt_translate_error_code()` (S53) maps `2` to `EINVAL`, `3` and `4`
to `ENOENT`, and **everything else** -- a missing root key, every
not-supported refusal, a failed save -- to `EUNKNOWN` (A34). A settings
command may also fail with another group's code (A32).

---

## 4. [SMP] Sequence numbers

* 8-bit, incremented by one per request (S1).
* The response `seq` **must** equal the request `seq` (S1).
* No uniqueness guarantee beyond 256 outstanding requests; wrap-around is
  expected and normal.
* **Not specified:** what a server does with a duplicate `seq`, or how a client
  should treat a response whose `seq` matches but whose `group`/`command`/`op`
  does not. smply treats a `(seq, group, command, op)` mismatch as an
  `UnexpectedResponse` and does **not** complete the pending request
  (see [ADR-0010](decisions/ADR-0010-request-correlation.md)).
* Late responses to timed-out or cancelled requests are unavoidable. smply
  keeps a bounded "retired sequence" set so late arrivals are discarded silently
  instead of being mis-attributed to a *later* request that reused the number.

---

## 5. [MGMT] OS management group (group 0)

Commands (S3, S7): `0` echo · `1` console echo control (unimplemented in Zephyr)
· `2` taskstat · `3` mpstat · `4` datetime · `5` **reset** · `6` **mcumgr params**
· `7` OS/app info · `8` bootloader info.

### Echo — op `0` (read) **or** `2` (write), group `0`, cmd `0` (S3, S13)

Request: `{ "d": (str) }`. Response: `{ "r": (str) }`, echoing `d` back
verbatim. The response op is `1` for a read request and `3` for a write.

The handler table registers echo under *both* the read and the write slot
(`[OS_MGMT_ID_ECHO] = { os_mgmt_echo, os_mgmt_echo }`, S13), which is why either
op is legal. Reset, by contrast, is registered write-only
(`{ NULL, os_mgmt_reset }`) and mcumgr params read-only
(`{ os_mgmt_mcumgr_params, NULL }`), so using the wrong op on those yields
`MGMT_ERR_ENOTSUP` rather than an answer.

The server places no length limit of its own on `d`; the bound is the SMP buffer
(`buf_size`, §8). A string that does not fit yields `MGMT_ERR_EMSGSIZE` from the
response encoder.

### System reset — op `2` (write), group `0`, cmd `5` (S3)

Request: empty CBOR map, or

```
{ "force": (int, opt), "boot_mode": (uint, opt) }
```

Response: op `3`, empty map on success.

Verified semantics:

* *"The device should issue response before resetting so that the SMP client
  could receive information that the command has been accepted."* ⇒ a reset
  response is **acceptance, not completion**. The link drops afterwards.
* A registered `CONFIG_MCUMGR_GRP_OS_RESET_HOOK` callback may **reject** the
  reset with an error.
* If a reset attempt returns `MGMT_ERR_EBUSY`, the client may retry with
  `"force" > 0`.
* **`"force"` is a CBOR boolean on the wire, not an integer** — see A15. The
  documentation (S3) says `(int)` and "force reset if value > 0"; the server
  (S13) decodes it with `zcbor_bool_decode`, at `main`, `v3.7.0` and `v3.5.0`
  alike. smply sends a boolean.
* The request body is parsed **only** when `CONFIG_MCUMGR_GRP_OS_RESET_HOOK` is
  enabled (S13): the whole decode block sits inside that guard. Without it,
  `"force"` is not read at all and every reset behaves as unforced.
* `"boot_mode"` requires `CONFIG_MCUMGR_GRP_OS_RESET_BOOT_MODE`. smply does not
  use it in the default DFU flow.

> ⚠ **Implementation-defined:** the delay between the response and the actual
> reset. smply must not assume the response implies the device is already down;
> it waits for a transport disconnect **or** a configurable grace timeout.
> Losing the response entirely (device resets first) is also possible — see
> §9 recovery.

### MCUmgr parameters — op `0` (read), group `0`, cmd `6` (S3)

Response: `{ "buf_size": (uint), "buf_count": (uint) }`.

`buf_size` is *"Single SMP buffer size, this includes SMP header and CBOR
payload"*. This is the **whole-SMP-message** budget of the server and is the
authoritative input for upload chunk sizing. `buf_count` is the number of such
buffers (relevant to how many requests may be in flight).

> ⚠ Optional command. Older/minimal servers return `MGMT_ERR_ENOTSUP`. smply
> must fall back to a conservative default (see §8).

### Bootloader information — op `0` (read), group `0`, cmd `8` (S3, S13)

Request: `{ "query": (str, opt) }`. Two response shapes:

* no `query` ⇒ `{ "bootloader": (str) }`, the bootloader's name. MCUboot
  answers `"MCUboot"`.
* `query: "mode"` ⇒ `{ "mode": (int), "no-downgrade": (bool, opt) }`. The
  mode is MCUboot's `enum mcuboot_mode` (§7). `no-downgrade` is present only
  when true.

`os_mgmt_bootloader_info()` (S13) answers `mode` only for MCUboot
(`CONFIG_BOOTLOADER_MCUBOOT`). A query it cannot answer yields
`OS_MGMT_ERR_QUERY_YIELDS_NO_ANSWER` in v2 (§3). With
`CONFIG_MCUMGR_GRP_OS_BOOTLOADER_INFO_HOOK`, an application callback can add
or override answers, so neither shape is guaranteed to be the whole map.

> ⚠ Optional command, behind `CONFIG_MCUMGR_GRP_OS_BOOTLOADER_INFO` (S57),
> off by default. A device without it answers `MGMT_ERR_ENOTSUP`, which is
> ordinary (A8).

### OS information — op `0` (read), group `0`, cmd `7` (S59) — not implemented

Request: `{ "format": (str, opt) }`, one letter per field: `s` kernel name,
`n` node name, `r` kernel release, `v` kernel version, `b` build date and time
(only with `CONFIG_MCUMGR_GRP_OS_INFO_BUILD_DATE_TIME`), `m` machine, `p`
processor, `i` hardware platform, `o` OS, `a` all. Response:
`{ "output": (str) }`, the fields in that fixed order whatever the order asked,
joined by single spaces. A missing or empty `format` means `s`; an unknown
letter is `OS_MGMT_ERR_INVALID_FORMAT` (rc 2) in v2. The output is built in a
stack buffer of `CONFIG_MCUMGR_GRP_OS_INFO_MAX_RESPONSE_SIZE` (default 256,
range 32 to 512); output that does not fit is `MGMT_ERR_EMSGSIZE`. With
`CONFIG_MCUMGR_GRP_OS_INFO_CUSTOM_HOOKS` an application callback may claim
extra letters, append text after the built-in fields, or replace the `o` name,
so the output is not guaranteed to hold only what was asked.

Two terms, used wherever smply compares boards:

* **Board name**: Zephyr's `CONFIG_BOARD`, the board alone, such as
  `nrf54l15dk`.
* **Board target**: Zephyr's `CONFIG_BOARD_TARGET`, the board name with its
  revision and qualifiers, `<name>[@<revision>]/<soc>[/<cluster>][/<variant>]`,
  such as `nrf5340dk/nrf5340/cpunet` or `nrf54l15dk@1.0.0/nrf54l15/cpuapp`.
  Cutting a board target at its first `/` or `@` gives its board name.

Letter `i` prints the **board target**. nRF Connect SDK's package manifest
(S60) writes a **board name** for the application image and, for a network-core
image, the board string the build was given, usually a board target. Neither
side normalises the other, so the two compare equal only as board names.

> ⚠ Optional command, behind `CONFIG_MCUMGR_GRP_OS_INFO` (S59), which has no
> default and is off. A device without it answers `MGMT_ERR_ENOTSUP`. smply
> does not send it; asking the device for its board is issue
> [#55](https://github.com/dtrussel/smply/issues/55).

---

## 6. [MGMT] Image management group (group 1)

Commands (S4, S6): `0` state of images · `1` image upload · `2`–`4` reserved,
unsupported in Zephyr · `5` image erase · `6` slot info.

### Slots and images (S4)

An *image* is a pair of *slots*: slot `0` = primary (running), slot `1` =
secondary (upload target). Zephyr supports at most two images today
(image 1 → `image-0`/`image-1`, image 2 → `image-2`/`image-3`).

### Get image state — op `0`, group `1`, cmd `0`

Request: empty map. Response:

```
{
  "images": [ {
      "image":     (uint, opt)   // absent iff device supports only one image
      "slot":      (uint)        // 0 = primary, 1 = secondary
      "version":   (str)         // imgtool version string
      "hash":      (bstr, opt*)  // MCUboot IMAGE_TLV_SHA; 32 or 64 bytes
      "bootable":  (bool, opt)   // absent == false, but usually sent
      "pending":   (bool, opt)
      "confirmed": (bool, opt)
      "active":    (bool, opt)
      "permanent": (bool, opt)
  } ... ],
  "splitStatus": (int, opt)      // unused by Zephyr
}
```

Verified semantics:

* **Absent boolean == `false` -- but a false flag is usually *sent*.** S4 says
  the flags are omitted when false. In the implementation (S14) that holds only
  under `CONFIG_MCUMGR_GRP_IMG_FRUGAL_LIST`; the default build encodes every
  flag explicitly, `splitStatus` included. So a client must treat *both* an
  absent field and a present `false` as false, and must never read "the key is
  there" as "the flag is set".
* **`"slot"` and `"version"` are the only non-optional fields**, and the server
  always writes both (S14).
* **`"version"` may be the literal `"<???>"`.** S14 substitutes it when
  `img_mgmt_ver_str()` fails, so a version string is not guaranteed to parse.
  Keep the raw string; parse separately and tolerate failure.
* **The version string is dotted, not `+`-separated.** `img_mgmt_ver_str()`
  (S15) formats `"major.minor.revision"` and appends `".build"` only when the
  build number is non-zero. imgtool's `"1.2.3+4"` is an *input* spelling, not
  what a device reports. Longest possible string: `"255.255.65535.4294967295"`,
  24 bytes with the terminator.
* **A slot whose `img_mgmt_read_info()` fails is skipped silently** (S14), which
  is the mechanism behind the "only valid images" rule below.
* **`"hash"` is not the hash of the file.** S4, verbatim: *"SHA256 hash of the
  image header and body. Note that this will not be the same as the SHA256 of
  the whole file, it is the field in the MCUboot TLV section…"* i.e.
  `IMAGE_TLV_SHA256` (S12). **This is a different value from the `"sha"` field
  used in upload** (§7). Confusing the two is the classic MCUmgr client bug.
* *"A response will only contain information for valid images, if an image can
  not be identified as valid it is simply skipped."* ⇒ an empty/short `images`
  array is normal after erasing a slot, and is **not** an error.
* `"image"` may be absent on single-image devices; smply defaults it to `0`.
* `"hash"` is optional only in MCUboot serial-recovery configurations
  (`CONFIG_BOOT_SERIAL_IMG_GRP_HASH`); *"MCUmgr in applications must support
  sending hashes."*
* **`"hash"` is `IMAGE_SHA_LEN` bytes, which is 32 *or* 64.** S16 defines it as
  64 under `CONFIG_MCUBOOT_BOOTLOADER_USES_SHA512` (with `IMAGE_TLV_SHA` then
  being `IMAGE_TLV_SHA512`) and 32 otherwise. Only those two; there is no
  SHA-384 variant of the symbol, and Zephyr's `modules/Kconfig.mcuboot` offers
  only the SHA-512 option. A client that assumes 32 bytes cannot talk to a
  SHA-512 device at all, which is why smply carries the length with the value.

### Set image state — op `2`, group `1`, cmd `0`

Request:

```
{ "hash": (bstr, opt), "confirm": (bool) }
```

* `confirm == false`/absent + `hash` ⇒ mark that image **for test** (trial boot;
  reverts on next reset unless confirmed).
* `confirm == true` ⇒ **confirm**. `hash` is optional here: *"the currently
  running application will be assumed as target for confirmation."*
* Response has the same shape as get-state (the refreshed image list).
* **A test with no hash is refused**, with `IMG_MGMT_ERR_INVALID_HASH` (S14):
  the server has no way to tell which image is meant. A hash of any length other
  than `IMAGE_SHA_LEN` gets the same code, before any lookup happens.
* Unlike reset's `force` (§9, A15), the decode result **is** checked here: a
  wrong-typed field fails the command with `MGMT_ERR_EINVAL` rather than being
  ignored.
* The write handler is registered as `NULL` under
  `CONFIG_MCUBOOT_BOOTLOADER_MODE_DIRECT_XIP`, `..._RAM_LOAD` and
  `..._FIRMWARE_UPDATER` (S14), so set-state answers `ENOTSUP` on those builds.

> ⚠ Setting `confirm: true` on a *pending, not-yet-booted* image makes the swap
> permanent without a trial. That is a legitimate but less safe mode; smply
> exposes it as an explicit non-default `UpdateMode`.

### Image upload — request op `2`, group `1`, cmd `1`

```
{
  "image":   (uint, opt)   // image number; only when off == 0; default 0
  "len":     (uint, opt)   // total image size; REQUIRED when off == 0
  "off":     (uint)        // REQUIRED always
  "sha":     (bstr, opt)   // SHA-256 of the WHOLE FILE; only when off == 0
  "data":    (bstr)        // chunk payload
  "upgrade": (bool, opt)   // only when off == 0
}
```

Response (op `3`):

```
{ "off": (uint, opt), "match": (bool, opt) }
```

**Verified server behaviour** (S10, S11 — these are the rules smply's upload
state machine is built on):

1. **`"sha"` is the SHA-256 of the entire file being uploaded**, not the MCUboot
   TLV hash. It tags the upload session and enables resume + final verification.
   Omitting it disables both.
2. **The first chunk must contain at least `sizeof(struct image_header)` = 32
   bytes**, or the server returns `INVALID_IMAGE_HEADER` (S11). Hard constraint
   on minimum chunk size.
3. **The server validates the MCUboot magic `0x96F3B83D` in the first chunk**
   and returns `INVALID_IMAGE_HEADER_MAGIC` otherwise (S11). Uploading a raw
   (unsigned/unwrapped) binary always fails.
4. **`"len"` must be present when `off == 0`**, else `INVALID_LENGTH` (S11).
5. **Offset mismatch is not an error.** S10/S11, verbatim: *"Request specifies
   incorrect offset. Respond with a success code and the correct offset."*
   The server drops the data and returns a **success** response carrying the
   `"off"` it expects. ⇒ **The server-returned `off` is authoritative. Never
   compute `next_off = off + sent`.** A device that has forgotten the session
   entirely -- it rebooted, or the session was reset -- has `area_id == -1` and
   an offset of zero, so a continuation gets `off == 0` and falls into rule 7
   with no special case needed (S11).
6. **Resume**: when `off == 0` and the supplied `"sha"` matches the in-progress
   session's hash, the server returns success with the current offset and does
   not restart (S11). The match is on the stored bytes *and* the stored length:
   the server "accepts SHA trimmed to any length by client" (S10) and remembers
   whatever it was given.
7. **Restart from zero can be requested by the server at any time.** S4,
   verbatim: *"It is possible that a server will respond to an upload with `off`
   of 0 … a client must re-send all the required and optional fields that it
   sent in the original first packet so that the upload state can be re-created
   by the server. If the original fields are not included, the upload will be
   unable to continue."* ⇒ **whenever the response `off` is 0, the next request
   must be a full first-packet** (`len`, `sha`, `image`, `upgrade`).
8. `off + len(data) > len` ⇒ `INVALID_IMAGE_DATA_OVERRUN` (S11).
9. `"match"` appears **only in the response to the final chunk** and only when
   `CONFIG_IMG_ENABLE_IMAGE_CHECK` is enabled (S10). `match == false` means the
   flashed bytes do not hash to the supplied `"sha"` ⇒ the upload must be
   treated as failed.
9a. **An upload can finish on the first packet, with no data transferred.**
   When `off == 0` and `"sha"` is a **full 32 bytes**, the server runs
   `flash_img_check()` over the target slot before writing anything; if the slot
   already holds exactly this image it answers `off == len` with
   `match == true` and resets its session (S10). A client must therefore handle
   "complete" on its very first response, and progress can jump straight from
   0 to 100 %. It also means a full `sha` answers "does the device already have
   this image?" without a separate image-state round trip. A truncated `sha`
   disables this check, and the `match` check with it.
9b. **A retransmitted final chunk is answered with `off == 0`, not `off == len`.**
   The server calls `img_mgmt_reset_upload()` once the image is complete (S10),
   so a duplicate arriving after its response was lost is inspected against a
   cleared session, mismatches, and gets the "wrong offset" answer of zero
   (rule 5). Read as rule 7 requires — restart with a full first packet — that
   is self-correcting: the already-present check in 9a then reports completion
   on the next round trip. Without `CONFIG_IMG_ENABLE_IMAGE_CHECK` the image is
   uploaded again instead, so a client needs a restart budget either way.
   **Confirmed on hardware**: the NUCLEO-WB55RG peer played exactly this
   sequence on every update while the final chunk shared the 5 s default
   deadline (A19), and the client counters showed one timeout and one late
   response per run.
9c. **`match` on the final chunk is computed even when no usable `sha` was
   sent, and is then `false`.** The final-chunk check -- unlike 9a's -- has no
   length guard: it hashes the flashed bytes and compares them against the
   stored `sha` **zero-padded to 32 bytes** (S10). A client that trimmed its
   `sha`, or omitted it entirely, therefore gets `match: false` on a perfectly
   good upload. Read with rule 9 ("`match == false` means the upload failed")
   that turns every such upload into a spurious failure. ⇒ **send the full
   32-byte `sha`, or be prepared to ignore `match`**; smply always sends it,
   and this is the concrete reason why.

10. `"off"` is only present in successful responses; on error it may be absent
    (S4).
11. `"upgrade": true` makes the server reject a non-newer version
    (`CURRENT_VERSION_IS_NEWER`). Comparison is major.minor.revision unless
    `CONFIG_MCUMGR_GRP_IMG_VERSION_CMP_USE_BUILD_NUMBER` is set — **version
    dependent**; smply does not set `upgrade` by default.
12. Erase of the target slot may happen implicitly on the first chunk and can be
    slow ⇒ the **first chunk needs a longer timeout** than subsequent ones.

### Image erase — op `2`, group `1`, cmd `5`

Request `{ "slot": (uint, opt) }`. **Synchronous and potentially very slow**
(S4) ⇒ needs its own long timeout.

* The default is not the constant `1`: the server computes *the slot opposite
  the active one of the active image* (S10), which is slot 1 in the
  ordinary case but need not be. Omitting the key is therefore better than
  sending `1`.
* A slot holding an image already marked for the next boot is refused with
  `IMG_MGMT_ERR_NO_FREE_SLOT`, which a v1 client sees as `MGMT_ERR_EBADSTATE`
  (see A16) -- that translation is where S4's `EBADSTATE` note comes from.
* Success is the **empty map**, or `{"rc": 0}` when the server was built with
  `CONFIG_MCUMGR_SMP_LEGACY_RC_BEHAVIOUR`. Zero is success in both shapes.

### Slot info — op `0`, group `1`, cmd `6`

```
{ "images": [ { "image": (uint),
                "slots": [ { "slot": (uint), "size": (uint),
                             "upload_image_id": (uint, opt) } ],
                "max_image_size": (uint, opt) } ] }
```

Requires `CONFIG_MCUMGR_GRP_IMG_SLOT_INFO`; `upload_image_id` requires
`CONFIG_MCUMGR_GRP_IMG_DIRECT_UPLOAD`; `max_image_size` requires
`CONFIG_MCUMGR_GRP_IMG_TOO_LARGE_*`. **All optional** ⇒ treat as best-effort
pre-flight information only.

**Not in S4: a slot entry may carry its own `"rc"`.** When `flash_area_open()`
fails for a slot, the server writes `{"slot": N, "rc": (int)}` for it -- no
`"size"`, no `"upload_image_id"` (S10). The value is a Zephyr
`errno`, and it is *nested inside the slot map*, so it can never be confused
with the message-level `rc` a client reads for the command's own result. A
client that requires `"size"` will reject an otherwise perfectly good response
from a device with one unreadable flash area.

`upload_image_id` also means two different things: with
`CONFIG_MCUMGR_GRP_IMG_DIRECT_UPLOAD` it is the global slot index plus one and
is emitted for every slot; without it, it is the *image* number and is emitted
only for slots that are not the active one (S10).

---

### Several images on one device (S35-S37)

Read from source for ADR-0021. None of it has been observed on a device.

* **The listing.** Two entries per image. `image` is `slot >> 1`, `slot` is
  `slot % 2`, and `image` is **omitted** when the device has one updatable
  image (A9). Each image's active slot is flagged `active`, including an image
  the device is not running, such as a network core or a staged image for
  another MCU.
* **Set-state by hash finds the slot across every image.** So marking and
  confirming by hash land on the right image without naming it.
* **A confirm without a hash targets the *running* image's active slot**
  (`img_mgmt_active_slot(img_mgmt_active_image())`). It can never confirm
  image ≥ 1. smply therefore always confirms by hash (ADR-0021), which for
  image 0 names the same slot.
* **Confirming an image that is not running is refused by default**:
  `IMAGE_CONFIRMATION_DENIED` unless
  `CONFIG_MCUMGR_GRP_IMG_ALLOW_CONFIRM_NON_ACTIVE_IMAGE_SECONDARY` or `_ANY` is
  set, and confirming a non-active slot needs
  `CONFIG_MCUMGR_GRP_IMG_ALLOW_CONFIRM_NON_ACTIVE_SLOT` (A27).
* **The upload's `image` is read only on a first packet** (`off == 0`), where it
  selects that image's unused slot, answering `NO_FREE_SLOT` if the slot is in
  use. Continuations write to the area the first packet chose. smply sending
  `image` only on first packets, including restarts, is therefore complete.
* **MCUboot checks dependencies at the boot that would swap.** An image whose
  `IMAGE_TLV_DEPENDENCY` names an image and minimum version that will not be
  present after this boot has its TEST or PERM swap downgraded to NONE: the new
  image is simply not booted. So in a multi-image update **every image must be
  marked before the single reset**, and "did not boot the new image" can mean
  "its dependency was not staged".
* **The comparison ignores the build number by default** (S41):
  `boot_compare_version()` compares major, minor and revision, and the build
  number only under `MCUBOOT_VERSION_CMP_USE_BUILD_NUMBER`. A dependency is
  satisfied when the depended-on image compares `>=` the minimum.
* **A device can act on smply's confirm** (S39). Zephyr notifies
  `MGMT_EVT_OP_IMG_MGMT_DFU_CONFIRMED`, with the confirmed image's number,
  once a confirm has been written, under `CONFIG_MCUMGR_GRP_IMG_STATUS_HOOKS`.
  That is where a coordinating MCU commits the image it applied to another
  MCU (ADR-0022).
* **A bootloader can be kept away from an image slot** (S40). MCUboot's
  image-access hooks let a coordinating MCU's bootloader leave image 1, the
  other MCU's firmware, unvalidated and unswapped. The alternative is a
  single-image MCUboot, with the application owning image 1's slot and
  trailer.

### MCUboot serial recovery is a different image server (S42-S46)

Read from source for the dual-MCU design, where a coordinating MCU updates
the second MCU through that MCU's own bootloader. smply does not talk to
serial recovery (issue [#54](https://github.com/dtrussel/smply/issues/54)); these facts bound what a device may do.

* **Recovery is chosen before any image is.** The entrance GPIO is read before
  `boot_go()` (S42), so it works whatever the application does, and an
  unconfirmed trial is still reverted by the `boot_go()` that runs when
  recovery resets. `BOOT_SERIAL_PIN_RESET` enters recovery on *every*
  pin reset, which a device that resets the MCU for other reasons must avoid.
* **The upload's `image` is a slot number** (S43), not the application's image
  number: 2 is the first image's secondary slot, and the default is the
  primary slot, overwritten in place with no trial.
* **Set-state acts on the secondary slot only** (S44). Marking an uploaded
  image for test works; confirming a trial running in the primary slot does
  not, because after the test swap the secondary slot holds the *old* image.
  A trial must be confirmed by the running application.
* **Its UART settings are the devicetree node's** (S45), so recovery on a
  shared UART runs at that node's baud rate and flow control.
* **A device can wait for smply to read the confirm back** (S46):
  `MGMT_EVT_OP_CMD_DONE` for group 1, command 0 marks the image-state read
  that follows smply's confirm.

## 7. [BOOT] MCUboot image and update semantics (S12, S18-S20)

### Image header — 32 bytes, **little-endian** (S18)

| off | size | field |
| --- | ---- | ----- |
| 0 | 4 | `ih_magic` = `0x96F3B83D` (`IMAGE_MAGIC`) |
| 4 | 4 | `ih_load_addr` |
| 8 | 2 | `ih_hdr_size` |
| 10 | 2 | `ih_protect_tlv_size` |
| 12 | 4 | `ih_img_size` (excludes header) |
| 16 | 4 | `ih_flags` |
| 20 | 1+1+2+4 | `ih_ver` = major, minor, revision(u16), build(u32) |
| 28 | 4 | `_pad1` |

`IMAGE_MAGIC_V1 = 0x96F3B83C` is the first image format and is not usable here;
recognising it separately turns "not an MCUboot image" into "an image from a
toolchain that is too old".

Flags of interest: `IMAGE_F_ENCRYPTED_AES128 = 0x04`,
`IMAGE_F_ENCRYPTED_AES256 = 0x08`. There is also a compression family
(`IMAGE_F_COMPRESSED_LZMA1 = 0x200`, `LZMA2 = 0x400`, `ARM_THUMB_FLT = 0x800`)
with its own `IMAGE_TLV_DECOMP_SHA` — out of scope, and a reason not to reject
unknown flag bits.

### TLV areas — the layout, from the scanner rather than the diagram (S19)

The trailer is **two contiguous areas**, and the rules below come from
`bootutil_tlv_iter_begin()`/`_next()`, which is what actually enforces them.
`struct image_tlv_info { u16 magic; u16 total; }` and
`struct image_tlv { u16 type; u16 len; }`, four bytes each, little-endian.

```
base = ih_hdr_size + ih_img_size
  [ image_tlv_info  magic = 0x6908 (PROT), total = ih_protect_tlv_size ]  optional
  [ entries ...                                                        ]
  [ image_tlv_info  magic = 0x6907 (INFO), total                       ]
  [ entries ...                                                        ]
prot_end = base + ih_protect_tlv_size
tlv_end  = base + ih_protect_tlv_size + <unprotected total>
```

* **`it_tlv_tot` includes the four-byte `image_tlv_info` header of its own
  area**, and `ih_protect_tlv_size` must equal the protected area's `it_tlv_tot`
  **exactly** — MCUboot refuses the image otherwise. A client that reads either
  as a payload size lands four bytes short on every signed image.
* **A protected magic with `ih_protect_tlv_size == 0`, or a non-zero
  `ih_protect_tlv_size` with no protected magic, is an error.** The two must
  agree.
* **The areas are walked as one run**, not separately: iteration starts at
  `base + 4` — inside the protected area when there is one — and when the cursor
  reaches `prot_end` it steps over the *unprotected* area's own four-byte header
  and carries on to `tlv_end`.
* **Every advance is `4 + it_len`, so it is ≥ 4 by construction.** A TLV scanner
  cannot spin on a zero-length entry: the entry header itself is always
  consumed. An iteration cap is still worth having, but it bounds *work*, not
  termination — do not document it as a loop guard.
* `it_len` is attacker-controlled: MCUboot checks the entry header fits, then
  that `it_len <= end - off - 4`, before using it for anything including the
  advance.

**The hash TLVs live in the unprotected area** (S20, `allowed_unprot_tlvs`):
`IMAGE_TLV_SHA256 = 0x10` (32 bytes), `IMAGE_TLV_SHA384 = 0x11` (48),
`IMAGE_TLV_SHA512 = 0x12` (64). Whichever is present is the value image-state
reports as `"hash"` (§6). It cannot be in the protected area, since it covers
the protected TLVs.

### Two different hashes — the key distinction

| Where | What it is | Length | Who computes it |
| ----- | ---------- | ------ | --------------- |
| upload `"sha"` | SHA-256 of the **entire file** as uploaded | always 32 | smply |
| image-state `"hash"` | `IMAGE_TLV_SHA`: SHA of **header + body** (+ protected TLVs) | `IMAGE_SHA_LEN`: 32, or 64 for a SHA-512 bootloader (§6, S16) | imgtool at signing time; read out of the file's TLVs or reported by the device |

The differing lengths are the second reason to keep them apart: smply gives them
different types (`Hash` and `ImageHash`), so passing one where the other belongs
does not compile rather than being caught in review.

### Swap types (S12)

`NONE` (1) · `TEST` (2) · `PERM` (3) · `REVERT` (4) · `FAIL` · `PANIC`.

Relevant DFU consequence: after `set-state(test)` + reset, MCUboot swaps and
boots the new image with `confirmed == false`. If the device resets again
**without** a confirm, MCUboot performs a `REVERT` back to the old image. This
is the rollback safety net that makes test-then-confirm the correct default.

The swap type is not stored as such: `boot_swap_type_multi()` (S21) derives it
from the magic, `image_ok` and `copy_done` flags in the two slots' trailers.
The table reduces to four rows:

| Secondary magic | Secondary `image_ok` | Primary `image_ok` | Type |
| --------------- | -------------------- | ------------------ | ---- |
| good | unset | any | `TEST` |
| good | set | any | `PERM` |
| any (primary magic good, `copy_done` set) | any | unset | `REVERT` |
| — otherwise — | | | `NONE` |

`boot_set_next(fa, active, confirm)` (S21) is the only thing MCUmgr calls to
change it, and it does exactly two things: confirming the **running** slot
writes `image_ok` there, which is what turns `REVERT` into `NONE`; marking the
other slot writes its magic, plus `image_ok` when the request also confirmed,
which is `TEST` or `PERM` respectively. So the observable state machine a client
sees is:

| Before | A reboot does | After |
| ------ | ------------- | ----- |
| `NONE` | boots the active slot again | `NONE` |
| `TEST` | swaps, boots the new image on trial | `REVERT` |
| `PERM` | swaps, boots the new image for good | `NONE` |
| `REVERT` | swaps **back** | `NONE` |

### Slot flags are derived, not stored (S14)

`img_mgmt_state_read()` computes every reported flag from the swap type. This
is the table, and it is what a client must reason with -- there is no per-slot
"pending bit" anywhere:

| Swap type | Active slot | Other slot |
| --------- | ----------- | ---------- |
| `NONE` | `active`, `confirmed` | — |
| `TEST` | `active`, `confirmed` | `pending` |
| `PERM` | `active`, `confirmed` | `pending`, `permanent` |
| `REVERT` | `active` | `confirmed` |

> ⚠ **The `REVERT` row is the signature of a trial boot, and it is easy to
> misread.** The image that is *running* reports `active` with **no**
> `confirmed`, and the slot holding the image it will fall back to reports
> `confirmed`. A client that treats "confirmed" as "this is the image we
> want" has it exactly backwards during the one window where it matters.

The table is the server's, not the bootloader mode's: the rollback HIL case
saw the `REVERT` row, then a revert on the next reset, under MCUboot
swap-using-offset (the WB55 bench) and swap-using-move (the BL54L15 bench,
2026-10-05), each with two slots listed during the trial.

`bootable` is unrelated to all of this: it comes from the image header's
`IMAGE_F_NON_BOOTABLE` flag, so it is a property of the flashed image rather
than of the boot state.

### Set-state is refused more often than S4 suggests (S14)

`img_mgmt_set_next_boot_slot()` applies a policy the specification does not
describe, and three of its rules change what a DFU flow can do:

* **Confirming a slot that is not the running one is denied**, with
  `IMG_MGMT_ERR_IMAGE_CONFIRMATION_DENIED`, unless the build sets
  `CONFIG_MCUMGR_GRP_IMG_ALLOW_CONFIRM_NON_ACTIVE_SLOT`. ⇒ **"upload then
  confirm, skipping the trial" does not work on an ordinary device.** The only
  portable way to make a new image permanent is test → reset → confirm, which
  is the safe order anyway. §6's warning about confirming a pending image
  describes a build option, not the default.
* **Marking the running slot for test is denied**, with
  `IMG_MGMT_ERR_IMAGE_SETTING_TEST_TO_ACTIVE_DENIED`.
* **While a swap is already scheduled, changing it is refused** with
  `IMG_MGMT_ERR_IMAGE_ALREADY_PENDING` -- including any `test` request during a
  trial boot. Re-requesting exactly what is already scheduled is a **success**
  that does nothing, so an idempotent retry is safe.

A hash that names no slot is `IMG_MGMT_ERR_HASH_NOT_FOUND`, and on any of these
failures the response carries the error **only**: the refreshed image list is
not appended.

### MCUboot modes (S56, S13, S14)

`enum mcuboot_mode` (S56), the number the bootloader-information command
reports (§5):

| # | Mode | Set-state (S14) | Revert |
| - | ---- | --------------- | ------ |
| 0 | single slot | handler present; no second slot | none |
| 1 | swap using scratch | yes | yes |
| 2 | upgrade-only (overwrite) | yes, but a test is a permanent copy | **none** |
| 3 | swap using move | yes | yes |
| 4 | direct-XIP | **no handler** (`ENOTSUP`) | **none** |
| 5 | direct-XIP with revert | yes | yes |
| 6 | RAM load | **no handler** | none |
| 7 | firmware loader | **no handler** | none |
| 8 | single-slot RAM load | handler present; never reported by Zephyr (A38) | none |
| 9 | swap using offset | yes | yes |

* **Zephyr's specification table (S3) is out of date.** It stops at 6 and
  calls 3 "swap without scratch". The enum is the authority (A37).
* **Zephyr's mapping has gaps.** `os_mgmt.c` (S13) maps the application's
  `CONFIG_MCUBOOT_BOOTLOADER_MODE_*` to the enum and reports `-1` for anything
  else. It has no branch for RAM load, RAM load with revert or single-slot RAM load, so all three report `-1` (A38).
* **Set-state's write handler is `NULL`** under `DIRECT_XIP`, `RAM_LOAD` and
  `FIRMWARE_UPDATER` (S10). The two "with revert" variants keep it, with their
  own boot-state reading (S14).
* **Direct-XIP uploads go to the slot opposite the active one** (S10). The
  image must be linked for that slot's address. The device checks the
  address at upload only under
  `CONFIG_MCUMGR_GRP_IMG_REJECT_DIRECT_XIP_MISMATCHED_SLOT`; otherwise a
  mislinked image uploads and then does not boot. SMP never reports slot
  addresses. A plain direct-XIP package carries one file per slot (S58).
* **Zephyr's image group does not support several images** under direct-XIP
  or RAM load (S10).
* **What image-state reports under direct-XIP** (S14, `img_mgmt_state_flags()`
  and `img_mgmt_get_next_boot_slot()`). MCUboot boots the newest valid slot,
  a tie going to the lower slot number:
  * **without revert**, the running slot is only `active`, **never
    `confirmed`**, and the other slot is `pending` and `permanent` exactly when
    MCUboot would boot it: its version is higher, or equal in a lower slot. An
    older or equal image in the higher slot is held but never booted;
  * **with revert**, the flags follow the ordinary table (§7 "Swap types"):
    the other slot boots only once marked (`BOOT_STATE_ONCE`, a trial) or
    confirmed (`FOREVER`), **and** only if its version wins as above. A trial
    nobody confirms reverts at the next reset.
* **Downgrade prevention.** `no-downgrade` (§5) is
  `CONFIG_MCUBOOT_BOOTLOADER_NO_DOWNGRADE`, set by hand to mirror MCUboot's
  `MCUBOOT_DOWNGRADE_PREVENTION` (S57), which direct-XIP cannot enable (S56).
  MCUboot compares with `boot_compare_version()` (S41): major, minor,
  revision, and the build number only under a build option the device does
  not report. An equal version is accepted. A refused image is erased at
  boot and the old one runs. Hardware prevention by security counter is not
  reported at all.

### What smply must *not* do

Signature verification, encryption, dependency-TLV evaluation and swap
management are MCUboot's job. See
[ADR-0009](decisions/ADR-0009-mcuboot-boundary.md).

---

## 8. [XPORT] Transport specifics

### Bluetooth LE (S2)

* **Service UUID** `8D53DC1D-1DB7-4CD3-868B-8A527460AA84`
* **Characteristic UUID** `DA2E7828-FBCE-4E01-AE9E-261174997C48`

  Both confirmed at their definition (S23), which spells them
  `BT_UUID_128_ENCODE(0x8d53dc1d, 0x1db7, 0x4cd3, 0x868b, 0x8a527460aa84)` and
  `BT_UUID_128_ENCODE(0xda2e7828, 0xfbce, 0x4e01, 0xae9e, 0x261174997c48)`.
* Requests: **GATT Write Without Response**. Responses: **GATT Notification**.
* *"If an SMP request or response is too large to fit in a single GATT command,
  the sender fragments it across several packets. No additional framing is
  introduced… Since GATT guarantees ordered delivery of packets, the SMP header
  in the first fragment contains sufficient information for reassembly."*

⇒ BLE fragment size is `ATT_MTU - 3`. This is a **transport** concern and is
completely independent of the MCUmgr upload chunk size.

#### Discovery: what the reference server advertises, and why it matters (S22)

A client has to find the device before any of the above applies, and the
specification says nothing about advertising. Zephyr's `smp_svr` sample does,
and the split is the part worth knowing:

```c
static const struct bt_data ad[] = {
        BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
        BT_DATA_BYTES(BT_DATA_UUID128_ALL, SMP_BT_SVC_UUID_VAL),
};
static const struct bt_data sd[] = {
        BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME,
                sizeof(CONFIG_BT_DEVICE_NAME) - 1),
};
```

* **The SMP service UUID is in the primary advertisement.** Filtering a scan on
  it is therefore reliable against the reference server, and works under a
  *passive* scan.
* **The device name is in the scan response, not the advertisement.** A passive
  scan never requests a scan response, so **a client that matches on name must
  scan actively** — otherwise it sees no name at all and reports "no such
  device" forever, which looks exactly like the device being switched off.

**A17.** This is the *sample's* choice, not a protocol requirement: nothing
obliges a product to advertise the SMP UUID, and a 128-bit UUID costs 16 of an
advertisement's 31 bytes, so some will not. A client should therefore prefer the
UUID filter but never *require* it — connecting by address must stay possible.
`examples/winrt_ble_dfu/scanner.cpp` scans actively for exactly this reason.

### UART / console (S2, S26-S29)

**Written from the server's own code** (S27) rather than from the transport
`.rst`. The `.rst` summary is right about
the markers and wrong, or at least ambiguous, about two things that decide
whether an implementation works: what the CRC covers, and what "124" counts.

Implemented as portable framing in `transports/serial/`, senders and receiver
both; the port is the application's
([ADR-0017](decisions/ADR-0017-serial-framing-placement.md)).

**One frame** is

    marker(2) || base64 || 0x0A

and is at most **127 bytes in total** (`MCUMGR_SERIAL_MAX_FRAME`, S26). Marker
and terminator are not encoded, so a frame holds at most **124 base64
characters**, which is at most **93 raw bytes** -- `((127 - 3) >> 2) * 3`, which
is the reference transmitter's own `max_input`. Those three numbers are
routinely conflated, and the old text here said "127-byte frame limit (124
payload)", which reads as 124 payload *bytes*.

**The body** carried across the frames of one packet is

    be16(len + 2) || packet || be16(crc)

where `packet` is the whole SMP message (8-byte header + payload) and
`len = packet.size()`. So:

* the length field **counts the CRC but not itself**;
* the CRC is computed **over the packet alone** -- not over the length prefix.
  The receiver does not recompute-and-compare: it runs the CRC over everything
  it accumulated *including* the two CRC bytes and requires **zero**, which for
  a non-reflected CRC with no final XOR is the same statement.

**The CRC is CRC-16/XMODEM**: polynomial `0x1021`, seed `0x0000`, **MSB-first,
no input or output reflection, no final XOR** (S29 documents `crc16_itu_t` in
exactly those words). Its published check value over `"123456789"` is `0x31C3`.
The name in the Zephyr source does not say which of the several `0x1021`
variants it is, and the reflected one is a plausible misreading that no round
trip within a client would catch.

**Every frame carries whole base64 quartets -- whole triplets of body bytes --
except the last.** The receiver base64-decodes each frame independently
(`mcumgr_serial_decode_frag()`), so a quartet split across two frames decodes
as nothing. This is the binding constraint on any splitting strategy, and it is
not stated anywhere in the documentation.

**The transmitter never splits the CRC across frames.** When the remaining data
would leave fewer than two spare bytes in the frame it defers one data byte to
the next one instead. So a packet of 183 or 184 bytes produces a *123*-byte
second frame where a naive packing would produce 127. A conforming receiver
accepts either; smply reproduces the reference's boundaries exactly, so that
any device tolerating Zephyr's own output tolerates smply's, and the unit suite
asserts byte-identity against a transcription of the C.

**The first frame carries `0x06 0x09`, every continuation `0x04 0x14`.** The
receiver pulls the two-byte length from the first frame's decoded bytes and
accumulates until it has that many. More than that is an error; a declared
length of two or fewer (a CRC and no packet) is an error.

**A line the receiver does not recognise is ignored, and partial state is
kept.** `mcumgr_serial_process_frag()`'s `default:` arm returns without freeing
its receive context. That is what makes the transport usable over a console
that also carries an echoing shell and a log backend -- see the UART
test-method finding below, where a third-party client could not complete an
upload over exactly that stream. A **continuation** frame arriving with nothing
in progress is different, and *is* fatal: it means the two ends disagree about
whether a packet is open.

A `0x06 0x09` arriving mid-packet silently abandons what was in flight
(`net_buf_reset`) rather than erroring -- the peer has plainly restarted.

**The device's netbuf holds the length prefix and the CRC as well as the
packet, so the largest SMP message it accepts over serial is `buf_size − 4`.**
`mcumgr_serial_process_frag()` (S27) base64-decodes every frame straight into
the tail of one `smp_packet_alloc()` buffer (S33) of
`CONFIG_MCUMGR_TRANSPORT_NETBUF_SIZE` bytes. It pulls the two-byte length off
the front only *after* the first frame is decoded, and the trailing CRC is
decoded into the buffer before it is checked. So the buffer must hold
`2 + packet + 2` bytes. A frame that does not fit makes `base64_decode()`
refuse with `-ENOBUFS` (S34), and the receiver frees its context and returns
nothing: **the request vanishes without a response**. Over BLE the same
buffer holds the packet alone, so `buf_size` is the whole-message limit there
and four bytes too generous here. smply's serial adapter reports the four bytes
from `Transport::message_overhead()`, and the core takes them off `buf_size`
(ADR-0024; A25).

**Neither `CONFIG_MCUMGR_TRANSPORT_UART_MTU` nor `..._SHELL_MTU` bounds what
the device will receive.** Both default to 256 and are returned by the
transport's `get_mtu` (S30, S32), but the receive path above is bounded by the
netbuf alone. None of the transport, SMP or serial sources read for this
section consumes `get_mtu`. smply's serial adapter nevertheless defaults its
`max_message_size()` to the same 256, because that is the value a device
built with defaults was configured and tested with, and it is below
`384 − 4`, the default netbuf's serial limit.

**The UART driver can drop a whole line for want of a buffer.** `uart_mcumgr.c`
(S31) assembles each line into one of `CONFIG_UART_MCUMGR_RX_BUF_COUNT` buffers
(default two), which are released only when the work item in S30 has decoded
them. A line that begins while both are held is ignored up to its newline,
with a log warning. A client writing a message's frames back to back is
therefore relying on the device's work queue keeping up with the wire. At
115200 baud a 127-byte frame takes about 11 ms, which is ample for a work item
that only base64-decodes. That is inferred from the source, **not measured**,
and the symptom if it failed would be a request that times out (A26). The
shell transport (S32) assembles bytes into netbufs of its own and does not
have this two-line limit.

**What a device prints on boot arrives as ignored lines.** MCUboot and the
Zephyr kernel print banners, and a UART log backend prints log lines, on the
same console that carries frames. None of them begins with a frame marker, so
the receiver ignores them (above). A log line longer than a frame is dropped
by the line splitter instead, and is counted there.

Raw UART (`CONFIG_MCUMGR_TRANSPORT_RAW_UART`) sends binary SMP with no framing
at all, and needs no framing module -- only a port. Not implemented.

### The three size limits — keep them distinct

| Limit | Owner | Source |
| ----- | ----- | ------ |
| **Transport fragment size** | transport | BLE `ATT_MTU-3`; serial **93 raw bytes per frame**, which is 124 base64 characters inside a 127-byte line (§8) |
| **Whole-SMP-message size** | server | OS `buf_size` (§5), else conservative default |
| **Upload chunk size** (`data` bstr length) | upload state machine | derived: `min(msg_budget) − header − CBOR overhead` |

`chunk = min(smp_message_budget − 8 (SMP header) − first_packet_cbor_overhead,
configured cap)`, where `smp_message_budget = min(server buf_size − transport
message overhead, transport max_message_size)`. The configured cap
(`kUploadChunkMax`, 512) bounds the *chunk*, after the overhead is subtracted,
not the message. The transport's message overhead is what the device's buffer
keeps beyond the message -- 4 over serial (the length prefix and CRC, above), 0
over BLE -- and comes off the server's buffer only (ADR-0024). The overhead must be computed for the **first** packet (which
carries `len`, `sha`, `image`) and applied to all chunks so the first packet
never overflows. Default budget when `buf_size` is unavailable: **256 bytes**
(the common Zephyr `CONFIG_MCUMGR_TRANSPORT_NETBUF_SIZE` default is 384; 256 is
safe). Minimum viable chunk is **32 bytes** (§6 rule 2).

**Measured on the bench peer:** `buf_size` **2475** and `buf_count` **4**, which
are exactly `CONFIG_MCUMGR_TRANSPORT_NETBUF_SIZE` and `..._NETBUF_COUNT` in that
build's `.config`. Two things follow. The width is about **6.5× the 384-byte
default** the paragraph above treats as typical, so a client that never asks for
`buf_size` leaves most of the link unused on a device like this one — the
conservative default is the right *fallback* and the wrong *assumption*. And the
count is the input open question **O3** was waiting for: the server can hold
four messages, so its buffering is not what limits smply to one outstanding
request. That limit is ADR-0010's retransmission reasoning, which is a
different argument and is still open.

---

## 9. Ambiguities, gaps and version dependencies

Recorded so future sessions do not rediscover them.

| # | Issue | smply's position |
| - | ----- | ---------------- |
| A1 | No SMP version negotiation exists. | Default to v1 requests; decode both error shapes always; v2 is opt-in. |
| A2 | Group error enums are append-only and grow per Zephyr release. | Never reject unknown `rc`; carry the numeric value through. |
| A3 | Reset response ↔ actual reboot delay is unspecified; the response may be lost. | Treat "reset accepted **or** transport disconnected" as the success condition, with a grace timeout. |
| A4 | Behaviour on duplicate/unexpected `seq` is unspecified. | Match on `(seq, group, command)`; mismatch ⇒ `UnexpectedResponse`, request stays pending until timeout. |
| A5 | Whether a server may send unsolicited notifications on the SMP characteristic. | Not used by groups 0/1. Unmatched responses are dropped and counted, never fatal. |
| A6 | `"match"` presence depends on `CONFIG_IMG_ENABLE_IMAGE_CHECK`. | Absence is not an error; presence with `false` **is**. |
| A7 | Implicit slot erase on first chunk has unbounded duration. **Measured on the bench:** 6.6 s from the first chunk to `Erased 0x22000 bytes of image slot` on the NUCLEO-WB55RG, where every flash operation is interleaved with the radio's activity. | Separate, longer `first_chunk_timeout` (default 30 s vs 5 s). The measurement leaves the default alone: a slot four times larger on a slower part could still approach it, and the constant is per-upload configurable. |
| A8 | `slot info` / `mcumgr params` are optional commands. | `ENOTSUP` is a normal outcome; fall back to defaults, never fail the update. |
| A9 | Single-image devices omit `"image"` in image-state entries. | Default to image `0`. |
| A10 | Whether the device accepts multiple in-flight requests. | Default **one** outstanding request. `buf_count` may later raise it; not in initial scope. |
| A11 | `upgrade` version comparison includes the build number only with a Kconfig option. | Do not set `upgrade` by default; expose it as an explicit option. |
| A12 | Erase (cmd 5) is synchronous and may take tens of seconds. | Dedicated long timeout; not part of the default DFU flow. |
| A13 | After a swap, whether the *new* image reports the same `"hash"` as the uploaded file's `IMAGE_TLV_SHA256`. | Verified true for non-encrypted images; for encrypted images it is **not** guaranteed. Encrypted-image DFU is out of scope — record as a known limitation. |
| A14 | MCUmgr allows several requests per packet in principle (S8 comment); Zephyr's SMP-over-BLE does not use this. | smply sends exactly one request per SMP message and expects one response per message. |
| A15 | **The documentation and the implementation disagree on the type of reset's `"force"`.** S3 specifies `(int)` with "force reset if value > 0"; S13 decodes it with `zcbor_bool_decode`, which accepts only CBOR `true`/`false` and rejects any integer. Worse, the server *discards* the decode result (`(void)zcbor_map_decode_bulk(...)`, with a comment saying a core command should continue with defaults), so an integer `"force"` is **silently ignored** and the reset proceeds unforced — no error tells the client its intent was dropped. | Encode `"force"` as a CBOR **boolean**, matching the implementation, which is what a device actually enforces. Omit the key entirely when not forcing, so the unforced request is the empty map the specification shows. Same in `v3.5.0` and `v3.7.0`, so this is not a recent regression. |
| A16 | **An image-group error code often does not survive the trip to a v1 client.** `smp_add_cmd_err()` (S17) always writes `err: {group, rc}` into the payload; but when the server has `CONFIG_MCUMGR_SMP_SUPPORT_ORIGINAL_PROTOCOL` and the request was SMP v1, `smp_handle_single_req()` translates the group code through `img_mgmt_translate_error_code()` (S10) and `smp_on_err()` then **discards the whole partial payload** and rebuilds it as flat `{"rc": …}`. The translation is lossy and many-to-one: `NO_FREE_SLOT`, `CURRENT_VERSION_IS_NEWER` and `IMAGE_ALREADY_PENDING` all become `EBADSTATE`; `HASH_NOT_FOUND`, `INVALID_TLV`, every flash failure and `INVALID_IMAGE_*` all become `EUNKNOWN`. With that Kconfig **off**, the same v1 client receives the `err` map untouched. | Decode both shapes on every response regardless of the version requested, which smply already does. Expose the group code when there is one (`image_error()`), and document that its absence is normal rather than a malformed reply. A caller that must distinguish `HASH_NOT_FOUND` from a generic failure needs SMP v2 -- another input to O2. |
| A17 | **Advertising the SMP service UUID is the sample's choice, not a protocol requirement**, and the device *name* is in the scan response rather than the primary advertisement -- so a client that matches on name must scan actively. Recorded in full, with the Zephyr source, in section 8 under "Discovery". | A row here because this table is where a future session looks: A17 existed only as prose sixty lines earlier, which is exactly the rediscovery section 9 exists to prevent. The detail stays in section 8; this is a pointer, not a second copy. |
| A18 | **The reference server's CBOR uses indefinite-length maps and arrays.** zcbor's `zcbor_map_start_encode()`/`zcbor_list_start_encode()` (S24) write `0xBF`/`0x9F` and close with `0xFF` unless `ZCBOR_CANONICAL` is compiled in, which `CONFIG_ZCBOR_CANONICAL` (S25) controls and nothing in MCUmgr selects. The pinned `smp_svr` build leaves it off, so *every* response from a stock Zephyr device is indefinite-length -- image state is `BF 66 "images" 9F BF ... FF FF ... FF`, and slot info ends in five consecutive breaks. Observed byte for byte on the NUCLEO-WB55RG peer (bench, 2026-09-08); the hand-built goldens were all definite-length, so this was invisible until hardware. RFC 8949 section 3.2.2 makes both encodings equally valid, and the specification says nothing about which a server uses. | Decode both. smply's reader now walks an array by peeking and skipping each element and decoding it from its own byte range, because QCBOR (1.6.1, and `master` as of 2026-09-04) mishandles consecutive indefinite-length breaks when a map is left with `QCBORDecode_ExitMap()` -- see `dependencies.md` and `src/cbor/reader.cpp`. Both encodings of every response shape are pinned by `tests/unit/test_cbor.cpp`, and the two device captures by `[hardware-golden]` cases. |
| A19 | **The response to the final upload chunk is delayed by the whole-image check.** With `CONFIG_IMG_ENABLE_IMAGE_CHECK` (S15, `img_mgmt.c`: the `off == size` branch calls `flash_img_check()`, which hashes the entire slot through `flash_area_check_int_sha256()` before the response is encoded), the device answers the last chunk only after reading and SHA-256-hashing every byte it stored. **Measured on the bench:** between 5.0 and 5.6 s for a 134 160-byte image on the NUCLEO-WB55RG (PSA/mbedTLS SHA-256 with `MBEDTLS_SHA256_SMALLER`), i.e. roughly 25 KiB/s -- past smply's 5 s default, so every update timed out on its last chunk, retransmitted it, was answered `off == 0` (rule 9b, now confirmed on hardware), re-sent a first packet and completed by the already-present check (rule 9a). It succeeded, and reported the transfer as skipped. **The latency is the part's, not the protocol's:** on the BL54L15 (nRF54L15, NCS v3.3.0, same Kconfig) the whole-image check of a 205 272-byte image answered within about 50 ms of the chunk before it (bench, 2026-10-05). | A separate `final_chunk_timeout` (default `kFinalChunkTimeout`, 30 s), chosen by the upload session when `off + length == image_size`; and `already_present` is only reported when the session had acknowledged nothing before the completing first packet. The latency is proportional to image size; a caller installing an image that fills a 408 KiB slot on a part this slow should expect about 16 s and size the option accordingly. |
| A20 | **A reset is silent on the link, and the central decides when it notices.** `os_mgmt_reset()` (S13) schedules `sys_reboot(SYS_REBOOT_WARM)` `CONFIG_MCUMGR_GRP_OS_RESET_MS` (250 ms) after the response and never terminates the connection, so the central learns of the reboot only by **supervision timeout** -- whichever timeout is in force. The reference server asks for a short one: with `CONFIG_MCUMGR_TRANSPORT_BT_CONN_PARAM_CONTROL` (`smp_bt.c`, `CONN_PARAM_SMP`: interval 6-9, supervision 42 × 10 ms) it requests 7.5-11.25 ms intervals and a 420 ms timeout while SMP traffic flows, and restores its preferred parameters 5 s after the last SMP packet. **Measured on the bench:** smply's adapter, resetting after a 19 s upload, saw `ConnectionStatusChanged` about 0.6 s after acceptance; a third-party client that connected, echoed and reset within two seconds saw the disconnect after **9.8 s**, twenty times in a row -- Windows had not yet applied the peer's parameters and used its own. The device itself was advertising again well before either. | The updater already treats "reset accepted" as success and waits for the disconnect **or** a grace timeout (A3; `disconnect_grace` 10 s). Do not shorten that grace: a reset issued right after connecting sits on the edge of it. Measure the device's return by *advertising*, never by the central's disconnect report (`tests/hil/tools/measure_reset.py`). |
| A21 | **The upload session does not survive a BLE disconnect, but does survive a client that merely stops sending.** Confirmed on the NUCLEO-WB55RG: an upload dropped at ~50 % by closing the GATT link, then resumed on a fresh connection with the same `sha`, is answered near **offset 0** -- the whole image is re-sent (18 s for 134 KiB). The same image abandoned by a client that *stops sending on a live link* and then resumed **by a second process** is answered at the offset already reached (~67 KiB) and continues. So the server keys its `img_mgmt` upload state to the BLE connection and discards it on disconnect (consistent with the state being reset in the disconnect handler), while a new connection that has not disconnected the old session inherits it. **Reproduced on the BL54L15 with NCS v3.3.0** (2026-10-05): after the link was dropped at half way the resume was answered at offset 180 of 205 272, and an upload abandoned by one process at 102 780 was resumed by the next at 102 960. This is not a contradiction of rule 6 -- the server's `off` is authoritative in every direction (rule 5) -- it is a measurement of *which* offset this server chooses. | A client must treat a reconnect-and-resume as possibly restarting from zero, which smply already does: `UploadDriver::restart()` sends a first packet and adopts whatever `off` comes back (design.md section 6). Do **not** assume a resume continues from the last acknowledged offset; size the reconnect and deadline budgets for a full re-upload. `FirmwareUpdater`'s reconnect path is unaffected for the *common* case, because an update interrupted by the **reset** (not mid-upload) has already finished the transfer; only an update whose link drops mid-upload pays the re-upload, and it still completes. |
| A22 | **Two behaviours surface only under back-to-back BLE load, not in an isolated case** (NUCLEO-WB55RG on a shared Intel radio). (1) `WinRtBleTransport::send()` returns `TransportBusy` when `state_->sending` is still set from a write coroutine whose fragments have gone out but which has not yet cleared the flag -- and the device's SMP notification can arrive *before* that, so the driver's next chunk is refused. The upload then ends with `TransportBusy` rather than being retried, although `TransportBusy` is defined as a retry request, not a link failure (design.md section 9). Seen on a plain upload the sixth case into a run, and on the interrupted/cancel cases where a drop leaves a write mid-flight. (2) On a rapid reconnect Windows returns a GATT service that has **no SMP characteristic** (`GetCharacteristicsForUuidAsync` empty) even with `BluetoothCacheMode::Uncached` -- the platform's own service cache, stale for a second or two after a reconnect. Each case passes in isolation; a sequential `run_hil.py --all` fails three of them on these two. **Re-measured before any fix** (two full sequential runs, 2026-09-09): 8 pass / 4 fail both times, but a *different* four -- run 1 already-present, both restart parts and rollback; run 2 restart part 2, corrupt, rollback and erase -- and **every** failure carried (1)'s error string, with (2) appearing in neither run. The failing set is therefore not a property of particular cases, and (2) is far rarer than (1). | **Both fixed in the transport, and the two fixes carry very different weight of evidence.** (1) The adapter no longer conflates "a writer is running" with "no further message may be accepted": `transports/common/send_queue.hpp` admits **one waiting message** beside the one being written, so the handover window stops being a refusal, and only a third message is refused. `TransportBusy` therefore still means the medium is genuinely behind. The bookkeeping is a header-only value type unit-tested on every platform (15 cases); the adapter's mutex guards it and no call crosses a `co_await`. **Evidence:** `run_hil.py --all` is green (12 pass, 0 fail, exit 0) where the same tree failed four cases before, neither busy string appears in any log, `HIL-METRIC deferred_sends` is non-zero on three, six and three cases across the three runs and `refused_sends` is zero throughout -- so the waiting slot was really used rather than the race merely not happening, and no message was accepted and then dropped. The suite's own `timeouts == 0` checks held. A negative control with the slot removed reproduces the failure with `refused_sends=1`, so the slot is what fixed it. (2) `connect()` re-runs **service** discovery -- not just the characteristic query, since the stale object is the service -- up to six times, 400 ms apart, closing the stale service in between, and only while a collection comes back *empty*; a bad status still fails at once. **This fix is not verified in the positive direction:** behaviour (2) did not reproduce in any of five full runs on 2026-09-09, and an instrumented build recorded discovery succeeding on the first attempt in 20 of 20 discoveries, so nothing disappeared when the retry was added. What is proven is that the path works: forcing the empty-characteristic condition makes `connect()` spend 3705 ms over its six attempts and fail with the right one of the two final messages. Its justification remains the observation above, not a failure that went away. Closing the previous link before reconnecting (`Rig::connect()`) was tried as a cause and is **uninformative** for the same reason; it is kept as hygiene, not reported as a fix. |
| A23 | **This server echoes the requested SMP version, and smply deliberately does not check that it does.** Two bench captures of the same device disagree in byte 0's version field -- the image-state and MCUmgr-params responses carry `0x09` (version bits `0b01`) and the slot-info response carries `0x01` (version bits `0b00`) -- because they were recorded through clients that asked in different versions. A later bench run drove the difference deliberately: the same request under `SMPLY_HIL_SMP_VERSION=1` and `=2` is answered in the version it was sent in, and a v2 request succeeds on the ordinary path as well as on a refusal. | Keep the version field out of the correlation key, which is what `SmpClient` already does (`src/smp/client.cpp` matches on sequence, group, command and operation). That is a robustness property rather than an omission: ADR-0010 discards a message whose correlation fails and leaves the request pending until it times out, so adding the version would turn a peer that answered in the *other* version -- which nothing in the specification forbids -- from a decodable response into a guaranteed timeout. Nothing here licenses *assuming* the echo: both error shapes are still decoded on every response, whatever was asked (A1). |
| A24 | **On a server with `CONFIG_MCUMGR_SMP_SUPPORT_ORIGINAL_PROTOCOL`, SMP v1 destroys image-group error codes many-to-one -- measured, not inferred.** The pinned peer sets that option. Two refusals provoked from an identical baseline, each issued once as v1 and once as v2 (bench, 2026-09-09): marking an absent image for test, which is `IMG_MGMT_ERR_HASH_NOT_FOUND` (8), and marking the *running* image for test, which is `IMAGE_SETTING_TEST_TO_ACTIVE_DENIED` (33). Under **v2** both arrive group-scoped and intact: `group=1 rc=8` and `group=1 rc=33`. Under **v1** both arrive as a flat `rc=1` (`EUNKNOWN`) with no group at all, so two distinct causes become one indistinguishable answer. This is A16's prediction confirmed on hardware, and the second data point is what makes it a demonstration of *loss* rather than of translation. | Confirms smply's position under A16 and answers the evidence half of open question **O2**: v1 stays the default and v2 stays an explicit application opt-in (`SmpClientConfig::smp_version`), because probing costs a round trip and a fallback path to learn what an integrator already knows, and defaulting to v2 fails outright against an older server. But the cost of v1 is **behavioural, not only diagnostic**: `src/dfu/update_state_machine.cpp` recovers a mark-for-test whose response was lost, and a recovery branching on `ImageError::ImageAlreadyPending` alone could never fire against this server under v1, where `image_error()` is always `nullopt`. That specific code was **not** provoked -- reaching it needs a pending swap plus a mark for a third image, and this bench holds two -- so it follows from the same measured mechanism rather than being measured itself. **Acted on** (2026-09-19): the recovery also accepts a group-less `SmpError::BadState`, which is what `img_mgmt_translate_error_code()` (S10) produces for `NO_FREE_SLOT`, `CURRENT_VERSION_IS_NEWER` and `IMAGE_ALREADY_PENDING` alike -- all three want the same re-read-and-replan. It is **not** extended to `EUNKNOWN`, the code this row actually measured, because the same table gives that to eighteen others including every flash failure. So the fix is traced to the translation table rather than to a provocation: code 28 has still never been seen on a bench. |
| A25 | **Over serial, the device's receive buffer holds the length prefix and the CRC as well as the SMP message** (section 8, S27, S33, S34), so the largest message it accepts is `buf_size − 4`, not the `buf_size` that mcumgr params reports. A message between the two is dropped with no response. **Observed on the BL54L15 bench (2026-10-07)**, over the shell transport, which decodes into the same netbuf through the same `mcumgr_serial_process_frag()`: with a 384-byte netbuf and the client's cap at 1024, an upload sized to `buf_size` sent its first packet twice and got no answer either time; sized to `buf_size − 4` it completed in 702 messages with no timeout (`serial-smallbuf` HIL case). | **Handled since ADR-0024.** A transport reports what the device's buffer keeps beyond the message (`Transport::message_overhead()`; the serial adapter returns `kSerialMessageOverhead`, 4), and the core sizes an upload's messages to `min(buf_size − overhead, max_message_size)`. The adapter could not do it alone, because it never sees `buf_size`. Pinned by unit and component tests and by `serial_dfu_pty_device_buffer`, whose stub drops a message above `buf_size − 4` as Zephyr does. |
| A26 | **The UART transport's driver holds at most `CONFIG_UART_MCUMGR_RX_BUF_COUNT` (default 2) undecoded lines** and drops a line that starts while both are held (S31). Inferred from the source, not observed. **Not observed on the shell transport either** (BL54L15 bench, 2026-10-05): four whole updates over `CONFIG_MCUMGR_TRANSPORT_SHELL` (`SHELL_RX_BUF_COUNT` 2, MTU 256) at 115200, frames written back to back, 1 188 SMP messages each, **0 timeouts**, 0 framing or CRC errors, on a console shared with the shell's echo and the log (43-45 lines ignored and 2-4 over-long lines dropped per run). That is the shell transport's buffer, not the UART transport's this row is about. | smply writes a message's frames back to back, as the reference transmitter's peer would. If it were ever observed, the symptom would be a timeout with no response, and the remedy a pause between frames in the adapter. Not implemented, because nothing has shown it is needed. |
| A28 | **A Zephyr server encodes every statistic as 32 bits.** `stat_mgmt_walk_cb()` (S49) widens a 16-, 32- or 64-bit counter into a `uint64_t`, and `stat_mgmt_cb_encode()` then writes it with `zcbor_uint32_put()`, so a 64-bit statistic above 2^32 − 1 arrives truncated to its low 32 bits. The specification (S47) says only `(uint)`. **Observed on the BL54L15 bench (2026-10-06)**, SMP v1 and v2: a `STATS_SIZE_64` counter holding 2^32 + 5 (the bench module's `smply_bench.big`) reads **5**. | Decode the full CBOR unsigned range into `std::uint64_t`: a server that sends 64 bits is within the specification, and smply cannot undo a truncation it cannot see. Documented at `StatisticsField::value`. |
| A29 | **An unknown statistics group is `INVALID_STAT_NAME`, not `INVALID_GROUP`.** `stat_mgmt_show()` (S49) first counts the group's entries, and a group that is not found fails that count, which it reports as `STAT_MGMT_ERR_INVALID_STAT_NAME` (3). `INVALID_GROUP` (2) is reachable only if the group disappears between the count and the walk. **Observed on the BL54L15 bench (2026-10-05):** the code is 3, as inferred -- but filed under group 63, not group 2, on that server's Zephyr revision (A35). | `StatisticsError` names both, and its documentation says which one a caller will see. Over v1 both become `ENOENT` (A34), which is indistinguishable from any other missing entry. Which group carries the code is revision-dependent (A35). |
| A30 | **A statistics walk that fails part-way writes its error *inside* `"fields"`.** `stat_mgmt_show()` (S49) opens the `fields` map and then walks the group; a walk failure calls `smp_add_cmd_err()`, which writes `"err": {...}` at the encoder's current position -- inside the map -- and the map is then closed. Over v2 the response is therefore `{"name": ..., "fields": {..., "err": {"group": 2, "rc": 5}}}`, with no top-level error. Over v1 with `ORIGINAL_PROTOCOL` the error is recorded on the side and the response rebuilt as a flat `rc` (S17), which is well-formed. The failure needs a statistic whose size is not 2, 4 or 8 bytes, which `STATS_SIZE_*` cannot declare, or a group vanishing mid-walk, so it is practically unreachable. Inferred from source. | smply's field decoder accepts only unsigned values, so a nested map in `fields` is `ErrorCode::CborDecode`, never a success with the error dropped. Recognising the nested `err` as a device error would mean a second error extractor inside a group, which ADR-0002's single extraction path rules out for a case this unlikely. Pinned by a unit test. |
| A31 | **A settings read returns at most `CONFIG_MCUMGR_GRP_SETTINGS_VALUE_LEN` bytes, and says so only when asked for more.** `settings_mgmt_read()` (S53) defaults `max_size` to `VALUE_LEN` (default **32**) and lowers a larger request to it, adding `"max_size": VALUE_LEN` to the response only in that case. What happens to a value longer than the buffer is the application's `h_get` handler's choice (it may truncate or fail), so a read without `max_size` of a value over 32 bytes is not portable. **The documentation (S51) says the response `max_size` equals `CONFIG_MCUMGR_GRP_SETTINGS_NAME_LEN`; the source uses `VALUE_LEN`.** The source wins. **Observed on the BL54L15 bench (2026-10-05)**, SMP v1 and v2, with a 40-byte value behind a handler that truncates: a read without `max_size` returned 32 bytes and no `max_size`; a read asking 64 returned 32 bytes and `"max_size": 32` (`VALUE_LEN`; `NAME_LEN` is also 32 there, so this run cannot tell the two apart -- the source still decides); a read asking 16 returned 16 bytes and no `max_size`. | `SettingValue::max_size` carries the reported limit, documented as "a value that filled it may be cut short". `read(name, max_size, ...)` exists for longer values. A reply longer than the size asked for is `CborDecode`. Reporting the documentation error upstream is an outward act: issue [#62](https://github.com/dtrussel/smply/issues/62). |
| A32 | **A settings command may fail with another group's error code.** With `CONFIG_MCUMGR_GRP_SETTINGS_ACCESS_HOOK`, the application's `MGMT_EVT_OP_SETTINGS_MGMT_ACCESS` callback (S53) may refuse with any `(group, rc)` it chooses, written as `smp_add_cmd_err(zse, ret_group, ret_rc)`, or with a flat `rc`. | `settings_error()` returns a value only for a group-scoped code whose group is `Group::Settings`; anything else stays in `Error::mgmt()` for the caller. |
| A33 | **Every name-taking command refuses an empty name, and silently shortens one containing a NUL.** Both groups' handlers (S49, S53) return `MGMT_ERR_EINVAL` for a zero-length name, and copy the name into a C string with `memcpy` and a terminator, so an embedded NUL makes the server act on the prefix -- a *different* setting or group -- with no error. A name of `..._NAME_LEN` bytes or more is refused: flat `EINVAL` for statistics, `KEY_TOO_LONG` for settings. Save distinguishes an **absent** `"name"` (save everything) from an **empty** one (`EINVAL`). **Observed on the BL54L15 bench (2026-10-05)** for the length limit only: a 32-byte statistics group name is a flat `EINVAL` under v1 and v2, and a 32-byte setting name is `KEY_TOO_LONG` under v2 and a flat `EINVAL` under v1. The empty and NUL-bearing names are refused by smply before sending, so the server's handling of them is still inferred. | smply refuses an empty name and a name with a NUL as `InvalidArgument` before sending, and bounds names by its own limits (`kMaxStatisticsNameLength`, `kMaxSettingNameLength`), which are above the servers' defaults: the device's lower limit still refuses with its own code. `save()` with no argument omits the key rather than sending an empty string. |
| A34 | **SMP v1 loses statistics and settings error codes many-to-one**, as it does image codes (A16). With `ORIGINAL_PROTOCOL`, statistics maps `INVALID_GROUP` and `INVALID_STAT_NAME` to `ENOENT` and `INVALID_STAT_SIZE` to `EINVAL`; settings maps `KEY_TOO_LONG` to `EINVAL`, `KEY_NOT_FOUND` and `READ_NOT_SUPPORTED` to `ENOENT`, and six others -- including `ROOT_KEY_NOT_FOUND` and every not-supported refusal -- to `EUNKNOWN` (S49, S53). Inferred from source; the image-group mechanism behind it was measured (A24). **Settings half observed on the BL54L15 bench (2026-10-05)**, each refusal provoked once under v1 and once under v2: `ROOT_KEY_NOT_FOUND` (5) → `EUNKNOWN`, `KEY_NOT_FOUND` (3) → `ENOENT`, `WRITE_NOT_SUPPORTED` (6) → `EUNKNOWN`, `KEY_TOO_LONG` (2) → `EINVAL`, and -- from a bench firmware that had not initialised its settings store -- `SAVE_NOT_SUPPORTED` (8) → `EUNKNOWN`; under v2 every one arrived group-scoped and intact. `READ_NOT_SUPPORTED` (4), from a handler with no getter, arrived as `(3, 4)` under v2 and a flat `ENOENT` under v1 (2026-10-06), so the settings half is observed in full except `DELETE_NOT_SUPPORTED`, `SAVE_FAILED_VALUE_TOO_LONG_TO_READ` and `UNKNOWN`. The statistics half did **not** hold on that server's revision: see A35. | `statistics_error()` and `settings_error()` return `nullopt` for a flat code, as `image_error()` does, and their documentation names the v1 translation. A caller that must tell a missing root key from a refused write needs SMP v2. |
| A35 | **Which group an unknown statistics group is filed under depends on the Zephyr revision -- measured.** `stat_mgmt_show()` (S49) reports the missing group with `smp_add_cmd_err(zse, <group>, STAT_MGMT_ERR_INVALID_STAT_NAME)`. Upstream Zephyr at the WB55 bench's pin (`e71ff182`) passes `MGMT_GROUP_ID_STAT` (2). The nRF Connect SDK v3.3.0 fork (`sdk-zephyr` `fd9204a0`, the BL54L15 bench) passes **`ZEPHYR_MGMT_GRP_BASIC` (63)** -- read in both sources, and observed on the BL54L15 (2026-10-05): under v2 the response is `err: {group: 63, rc: 3}`, so `statistics_error()` is `nullopt`; under v1 with `ORIGINAL_PROTOCOL` the code goes through group 63's translation rather than stat_mgmt's and arrives as a flat **`EUNKNOWN`** (1), not the `ENOENT` A34 inferred. The over-long-name refusal (a flat `EINVAL`, returned before the group lookup) is the same on both. | Nothing in smply changes: decoding is per response, and group 63 is carried through as a `MgmtError` like any other (`Group::ZephyrBasic`). A caller that must recognise "no such statistics group" across server revisions cannot rely on `statistics_error()` alone; under v2 it should also accept `(ZephyrBasic, 3)`, and under v1 the answer is indistinguishable from any other failure. `test_hil_mgmt.cpp` accepts either variant and records which one it saw. |
| A36 | **BLE upload throughput is set by the connection interval in force during the upload, and the peer asks for a fast one only once.** With `CONFIG_MCUMGR_TRANSPORT_BT_CONN_PARAM_CONTROL`, `smp_bt.c` (S2) requests its SMP parameters (7.5-11.25 ms) on the first SMP packet of an idle period, sets `CONN_PARAM_SMP_REQUESTED`, and afterwards only pushes back the 5 s restore timer (`conn_param_smp_enable()`); it never re-requests. **Measured on the BL54L15 bench (2026-10-06)**, three clean updates in each of two orders, link logged by the bench module: every upload ran on 2M PHY with data length 251 and ATT MTU 498, but in three of them a later update set **45 ms** while SMP traffic was flowing -- so not the peer's restore -- and the upload stayed there (chunk acknowledgements p50 **90 ms**, update 36 s); in the other three the 7.5 ms update came last (p50 **38 ms**, 20 s). That the 45 ms update is the central's (Windows) is an inference: it is inside the peer's preferred range (`BT_PERIPHERAL_PREF` 30-50 ms) and the peer did not ask for it. Which order occurs correlated with the baseline image in each run here and the reverse way in the previous iteration, so it is ordering, not image content. | No protocol change: smply's sizing and pacing are unaffected, and the update is correct either way. A central that wants the fast interval can ask for it itself -- Windows 11 documents `BluetoothLEDevice.RequestPreferredConnectionParameters`, not yet tried here -- which is an adapter option (issue [#87](https://github.com/dtrussel/smply/issues/87)), not a core one. A peer can re-request; that is the device's design. |
| A37 | **Zephyr's group 0 specification lists MCUboot modes 0-6 only**, and names 3 "swap without scratch". MCUboot's `enum mcuboot_mode` (S56) runs to 9: 7 firmware loader, 8 single-slot RAM load, 9 swap using offset; 3 is swap using move. | Decode the mode against the enum, not the table. A number outside it is reported as unknown with its value kept (A2). |
| A38 | **The RAM-load builds report mode `-1`.** Zephyr's mapping in `os_mgmt.c` (S13) has no branch for `CONFIG_MCUBOOT_BOOTLOADER_MODE_RAM_LOAD`, `_RAM_LOAD_WITH_REVERT` or `_SINGLE_APP_RAM_LOAD` (all three exist in `modules/Kconfig.mcuboot`), although the enum has values 6 and 8. The with-revert variant keeps set-state (S14) and so updates like a swap device. `-1` therefore means "Zephyr did not map this build", not "no MCUboot". | Treat `-1` like no answer: the mode is unknown. |
| A27 | **Image ≥ 1 cannot be confirmed the way image 0 can.** A hashless confirm names the running image, and a confirm of a non-running image is refused unless `CONFIG_MCUMGR_GRP_IMG_ALLOW_CONFIRM_NON_ACTIVE_IMAGE_*` is set (§6, S35). | smply confirms by hash, always. An image the device commits itself -- the staged image of a second MCU -- is `CommitBy::Device`, and smply waits for the device to report it applied rather than confirming it (ADR-0021, `docs/multi-image.md`). |

### Test-method correction (not a protocol inference)

The original testing section 6 called `mcumgr-client` Zephyr-supported and
requested its BLE/HCI trace. Zephyr's
[tool inventory](https://docs.zephyrproject.org/latest/services/device_mgmt/mcumgr.html#tools-libraries)
explicitly describes the external clients as third-party tools. The installed
`mcumgr-client` 0.0.9 exposes serial and UDP, not BLE. The cross-check therefore
retains its UART state comparison and adds `smpmgr` for BLE state/HCI comparison (ADR-0015).
This changes the evidence collection procedure, not any SMP behaviour. Neither
client is used to infer protocol requirements.

### Test-method finding: the UART arm is an oracle, not a third client

`mcumgr-client` 0.0.9 over the shell transport is **reliable for short state
reads and could not complete a 134 KiB upload** against the pinned peer in any
configuration tried (bench, 2026-09-09). Recorded because it changes what the
cross-check is: two BLE clients compared against each other, with UART as an
independent oracle — not three clients compared three ways.

What was tried, and what each did:

| `--linelength` | outcome |
| --- | --- |
| 128 (its default) | `Error: wrong sequence number`, 21 s in |
| 127 | ran ~5 minutes, then `Error: Operation timed out` |
| 124, `--mtu 256` | `Error: read error, expected: 6, read: 61`, 24 s in |

The first row is worth knowing for its own sake: **the tool's default line length
is one byte above Zephyr's shell frame limit**, which section 8 records as 127
(124 payload). Anyone reusing this tool over UART should set it explicitly.

The remaining failures are its own framing errors, always mid-transfer and never
at the start, and the third reads extra bytes where it expected few. The peer's
console UART carries an interactive, echoing Zephyr shell *and* a raw UART log
backend in deferred mode (`CONFIG_MCUMGR_TRANSPORT_SHELL=y`,
`CONFIG_SHELL_BACKEND_SERIAL=y`, `CONFIG_LOG_BACKEND_UART=y`,
`CONFIG_LOG_MODE_DEFERRED=y` in that build's `.config`), so the stream carrying
SMP frames also carries asynchronous device output at times nothing coordinates.
**That is a strong indication and not an isolated cause**: it was not confirmed
by capturing the interleaving, because only one process may hold the port and
the peer's shell has no `log` command to suppress output at runtime. Chasing it
further would be debugging a third-party client's transport, which smply does not
implement and which ADR-0015 puts outside what these tools are for.

Nothing here is a protocol inference and nothing about smply changes: smply does
not implement a UART transport. The oracle role is unaffected and was exercised
throughout — with the caveat that the **first** read after a baseline flash can
come back empty while the device is still booting, which is why `oracle_state()`
retries three times.

---

## 10. [MGMT] Statistics management group (group 2)

Commands (S47, S48): `0` group data · `1` list groups. Both handlers are
registered read-only (`{ stat_mgmt_show, NULL }`, `{ stat_mgmt_list, NULL }`,
S49), so a write op on either yields `ENOTSUP`. The group needs
`CONFIG_STATS` and `CONFIG_MCUMGR_GRP_STAT` on the device. Error codes are in
§3.

### Group data — op `0` (read), group `2`, cmd `0`

Request: `{ "name": (str) }`. Response: op `1`,

```
{ "name": (str), "fields": { (str)<entry>: (uint), ... } }
```

* **Protocol-defined** (S47): the request names a group registered with
  `STATS_INIT_AND_REG`; the response echoes the name and maps each entry to an
  unsigned value.
* **Zephyr-specific, from source** (S49, S50): the name must be
  1 to `CONFIG_MCUMGR_GRP_STAT_MAX_NAME_LEN − 1` bytes (31 by default), or the
  answer is flat `EINVAL` (A33). The response `name` is the request's, byte for
  byte. Every group and field name the server encodes is cut at
  `MAX_NAME_LEN` by `zcbor_tstr_put_term()`. Entries come in the order the
  group's struct declares them (`stats_walk()`), and their names are that
  struct's members, so a repeat is not something a device sends (inferred).
* **Values are 32 bits on the wire from a Zephyr server** (A28), though a
  statistic may be declared 64 bits wide.
* An unknown group is `INVALID_STAT_NAME` (A29). A walk failure after `fields`
  is opened nests the error inside it (A30).
* The server caps neither the number of groups nor of entries: only the SMP
  buffer does. A group that does not fit fails with `EMSGSIZE`.
* With `CONFIG_MCUMGR_SMP_LEGACY_RC_BEHAVIOUR` a success also carries
  `"rc": 0`.

smply: `StatisticsManagement::read_group()`. Requires `name` and `fields`,
bounds the entry count by `limits::kMaxStatisticsFields` and every name by
`limits::kMaxStatisticsNameLength`, refuses a repeated field name, and ignores
unknown keys.

### List groups — op `0` (read), group `2`, cmd `1`

Request: empty map. Response: op `1`, `{ "stat_list": [ (str), ... ] }`,
possibly empty (S47). The server always writes the key (S49); names are in
registration order and cut at `MAX_NAME_LEN`.

smply: `StatisticsManagement::list_groups()`. A missing `stat_list` is a decode
failure; the count is bounded by `limits::kMaxStatisticsGroups`.

---

## 11. [MGMT] Settings management group (group 3)

Commands (S51, S52): `0` read/write · `1` delete · `2` commit · `3` load/save.
Two IDs carry two handlers each, told apart only by the operation (S53):

| cmd | read op (`0`) | write op (`2`) |
| --- | ------------- | -------------- |
| `0` | read one setting | write one setting |
| `1` | — (`ENOTSUP`) | delete one setting |
| `2` | — (`ENOTSUP`) | commit |
| `3` | load | save |

The group needs `CONFIG_SETTINGS`, `CONFIG_SETTINGS_RUNTIME` and
`CONFIG_MCUMGR_GRP_SETTINGS`. The S51 documentation notes that the Zephyr group
extends the original MCUmgr "config" group, whose clients should still work for
read and write. Error codes are in §3.

**Values are binary.** `"val"` is a CBOR byte string, and the documentation
(S51) says the type *"cannot be specified through this and must be known by the
client"*. smply never interprets it.

### Read — op `0`, cmd `0`

Request: `{ "name": (str), "max_size": (uint, opt) }`. Response:
`{ "val": (bstr), "max_size": (uint, opt) }`.

* `max_size` is decoded as 32 bits (`zcbor_uint32_decode`, S53). Without it the
  server reads up to `CONFIG_MCUMGR_GRP_SETTINGS_VALUE_LEN` bytes (default 32);
  a larger request is lowered to that and the response then carries
  `"max_size": VALUE_LEN` (A31). The value is what `settings_runtime_get()`
  returned, so it is never longer than the size read.
* Name rules as in A33; a name of `CONFIG_MCUMGR_GRP_SETTINGS_NAME_LEN` bytes or
  more is `KEY_TOO_LONG`. A missing setting is `KEY_NOT_FOUND`, a name whose
  first component no handler owns is `ROOT_KEY_NOT_FOUND`, a handler without
  a getter is `READ_NOT_SUPPORTED`.
* On a heap-buffer build the server allocates `max_size` bytes, so an
  unreasonable size fails with `ENOMEM`.

smply: `SettingsManagement::read()`, with or without a `max_size` of 1 to
`limits::kMaxSettingValueLength`. A reply longer than the size asked for is a
decode failure.

### Write — op `2`, cmd `0`

Request: `{ "name": (str), "val": (bstr) }`. Response: empty map. The server
passes the bytes to `settings_runtime_set()` (S53), which calls the handler's
`h_set`; nothing is written to storage (see save). The value's size is bounded
only by the SMP buffer.

smply: `SettingsManagement::write()`, bounded by
`limits::kMaxSettingValueLength` (Zephyr's `SETTINGS_MAX_VAL_LEN`, S55).

### Delete — op `2`, cmd `1`

Request: `{ "name": (str) }`. Response: empty map. Calls `settings_delete()`,
which removes the stored value (S53).

smply: `SettingsManagement::erase()`.

### Commit — op `2`, cmd `2`; load — op `0`, cmd `3`

Request: empty map. Response: empty map. Commit calls `settings_commit()`, load
calls `settings_load()` (S53). Neither reports the result of that call: only
the access hook can make them fail.

smply: `SettingsManagement::commit()` and `load()`.

### Save — op `2`, cmd `3`

Request: `{ "name": (str, opt) }`. Response: empty map.

* An **absent** `name` saves everything (`settings_save()`); a present one saves
  that subtree (`settings_save_subtree()`), or that single setting with
  `CONFIG_SETTINGS_SAVE_SINGLE_SUBTREE_WITHOUT_MODIFICATION`. An **empty**
  `name` is `EINVAL` (A33).
* A failure is `SAVE_NOT_SUPPORTED` for `-ENOENT`/`-ENOTSUP` (and `-ENOSYS` with
  the single-setting option), `SAVE_FAILED_VALUE_TOO_LONG_TO_READ` for `-EDOM`,
  and `UNKNOWN` otherwise.

smply: `SettingsManagement::save()` saves everything and sends the empty map;
`save(name)` saves one subtree. There is no empty-string sentinel. Both take an
optional `SaveOptions::timeout`: a save writes storage, and how long that takes
is the backend's (a flash backend may garbage-collect first), which the
protocol does not bound. Not measured.

### The access hook

With `CONFIG_MCUMGR_GRP_SETTINGS_ACCESS_HOOK`, every command first notifies the
application, which may refuse with a flat `rc` or with any group's code (A32),
and for a write may inspect and change the value.
