# JieLi OTA lockout: investigation and experimental fix

**Do not flash the experimental build on customer panels.** It does not
bootstrap itself onto devices already stuck on 109–114. The draft enables ordinary builds and removes the WebUI's initial-install pause for testing. Flash write protection and verification remain in place.

## What the SDK actually does

The pinned AC63 SDK (fdc018de81629e21e594d677cf05f87d288be0f0) contains LLVM
bitcode, not just machine-code libraries. Using its own clang
('-target pi32v2 -S -emit-llvm -x ir'), we inspected these archive members:

- update.a / download_loop.c.o: dual_bank_update_loop reads local and remote
  bank directory entries, compares both bank addresses, then downloads into
  the inactive bank. It verifies the stored ciphertext CRC before marking
  the new bank. It increments the active boot record's version and writes
  the new 32-byte record, but does not check that final write's return value.
- update.a / flash_fs_api.c.o: local_flash_op_check_align_mode reads the
  existing flash header; ufw_head_check in download_loop selects an incoming
  variant with matching filesystem version, alignment and boot offset.
  flash_erase_by_blcok_n_sector issues logical page (3), sector (2) and block
  (1) erase calls for unaligned ranges and ignores their return values.
- cpu.a / vm.c.o: sfc_erase maps 3 to the NOR driver's 256-byte erase
  (command 204, opcode 0x81), 2 to 4 KiB (command 200, opcode 0x20) and 1 to
  64 KiB (opcode 0xD8). sfc_erase returns success for recognized operations
  without propagating the NOR driver's result. sfc_write also reports the
  requested length regardless of the underlying write result.

The stock 256-byte layout can place the inactive first bank's boot record
and first application bytes in a physical sector shared with boot code.
For chips that ignore 0x81, the first stock-to-custom install can work if
the destination bytes are erased. The next install can fail since NOR
programming cannot change a cleared bit back to 1. A CRC error is consistent
with this; actual flash IDs, sector contents and bus traces from affected
hardware are still needed to confirm the diagnosis on each model.

Merely selecting flash2.bin, changing EOFFSET or removing flash.bin from a
new package does not move the existing bank addresses: the old updater
checks the running flash layout before writing. TestBox's alternative
Bluetooth transport uses the same dual-bank update loop in this SDK build.
The original openipixelcolor JieLi port rejects C000/C001 OTA and implements
internal-flash write/program as stubs. Rescue mode pauses display but still
uses the same updater.

## Existing stuck panels: offline assessment

The legacy updater can only install a file if all required bits in its
unerasable prefix are already compatible. The offline tool checks this
necessary condition on the *encrypted physical bytes*, not decoded app.bin:

    python3 firmware-jieli/tools/ota_recovery_check.py \
        firmware-jieli/boards/tr2311r002 candidate.ufw \
        --variant flash.bin --active-bank 2 --stock-ufw original-stock.ufw

This requires the exact stock image originally occupying bank 1, active
bank 2 and the assumption that the failed page erases never restored bits.
It gives a conditional lower bound: previous failed writes can add conflicts.
With an independently obtained exact raw 1 MiB flash snapshot, use
'--raw-dump snapshot.bin' instead to also assess the fixed boot-record
fields. The old SDK's reserved bytes/CRC are not fully predictable. The
tool never sends a packet or writes a file and a passing result does not
prove bootability.

There is currently no verified way to read or repair the affected internal
flash through the Bluetooth commands in released openipixelcolor. A specially
constructed recovery package would need to pass these physical constraints
and preserve the boot record. Do not bypass integrity verification or send
arbitrary reserve-area erase requests. A USB recovery route remains necessary
as a fallback until a Bluetooth bootstrap has been demonstrated.

## Experimental firmware fix

The new default JieLi build uses an exact-hash-checked patch of the pinned
download_loop bitcode. The original SDK archive is untouched. The patch
routes only the normal dual-bank app writes/erases through a shim, verifies
physical flash readback, rejects writes that would require a 0-to-1
transition, and refuses to report success when the final boot record is not
actually written. All JieLi builds now use these changes for testing.

The erase shim tries native page erase, then groups the affected bytes into
one read/modify/erase/restore operation per physical sector, preserving every
other byte and verifying the result. It checks the actual bank metadata
and rejects ranges overlapping the active application, VM, or SDK write
protection. The experiment never disables write protection. If the SDK
protects a sector shared with uboot, the fallback fails rather than
overriding that protection.

**Power loss between a shared-sector erase and restoration can corrupt
uboot.** No RAM-only implementation can make that operation atomic. A
failed restore is detected but may already have damaged the bootloader.
For this draft, normal builds include the experiment and the fork publishes it for testing. Do not treat it as production-ready.

Build only on a development machine:

    python3 -I firmware-jieli/build.py --board tr2311r002 --version 115 \
        --out /tmp/oipc-lab

The draft must not be merged as a recovery release based on these tests
alone. Before any customer test:

1. Use a sacrificial panel with a known working hardware recovery procedure,
   and obtain a complete raw dump and JEDEC flash ID.
2. Confirm that the stock layout, active bank address and actual erase
   capability agree with the model. Verify all preserved bytes against
   the dump, including the bootloader and active-bank metadata.
3. Install the experimental firmware from stock, then reinstall it from
   itself twice (both directions), install a different version and return
   to stock. Repeat with a page-capable 32 x 16 and the affected 96 x 16 /
   48 x 24; the UART-backed 192 x 32 must be tested separately.
4. Record actual updater status, raw boot records, and readback CRCs.
   Do not test interrupted power on a panel without hardware recovery.
5. Do not merge or promote the experimental deployment as production-ready until both a safe long-term solution and a viable recovery path for existing devices have been validated.

## Automated checks

    cc -std=c11 -O2 -Wall -Wextra -Werror \
        firmware-jieli/tests/ota_erase_test.c -o /tmp/erase-test
    /tmp/erase-test
    python3 firmware-jieli/tests/ota_recovery_test.py

The NOR simulator includes ignored page erase, native page erase, already
erased flash, protected sector, ignored sector erase, failed restore, and
invalid ranges. The recovery tests use synthetic packages, not stock code.
These tests are not hardware verification.

## Existing-panel recovery lab: three routes and stop conditions

Collect the report from [the recovery lab](../webui/recovery.html) before trying
another update or rebooting. It performs only version, health, panel-info,
and authenticated RCSP target-info queries. It does not upload or start an
update. The report excludes device names and Bluetooth IDs. Save it locally;
for a UART-backed family 29 panel, AE00 may be absent by design.

### A. Legacy-compatible UFW

Use the exact original stock UFW if available (do not commit vendor files).
Collect the D2 report while the failed update note is still in RAM. On the
host, compare all available valid candidate files, for example the exact
stock file and the fork build:

    python3 -I firmware-jieli/tools/ota_recovery_batch.py \
      firmware-jieli/boards/tr2311r002 candidates/*.ufw \
      --stock-ufw original-stock.ufw --report report.json --assume-first-install

Use --assume-first-install only if there has been exactly one successful
update from the original factory image, not for a device with unknown
history. An exact raw dump, if obtained independently, replaces stock
mode and provides the actual active boot counter. The report can identify
the variant and bank but cannot read the boot counter or flash contents.

**Candidate-independent blocker:** in the pinned SDK's download_loop,
the new boot record's 16-bit counter is always the active record's counter
plus one. This counter is unrelated to the firmware's displayed version.
The factory image made by ufw_pack uses counter zero, whose two encrypted
bytes are 7c f8. After exactly one successful install the active bank
counter is 1, so the next record must contain counter 2 (7e f8). A
256-byte erase that truly did nothing leaves a required 0-to-1 transition
at boot-record offset +6. Even a byte-identical app, CRC tuning or a
custom linker layout cannot change this mandatory counter. Subsequent
failed programming can only clear additional bits. This is a conditional
proof, not a hardware observation; actual factory counter, active bank,
and failed erase behavior must be verified. The old SDK also ignores the
final boot-record write return, so apparent OTA success is not proof of boot.

Only if this check does not rule out a candidate should we investigate
a specially linked UFW with compatible ciphertext prefix and valid
directory/application/boot CRCs. Do not manufacture or flash a candidate
by skipping integrity checks. No such recovery image has been established.

### B. Alternative vendor transport

The recovery lab queries RCSP target-info opcode 03 only, after the normal
authentication, and reports dualBank, needLoader and mandatory. This probe
has a fake-panel test that asserts no update or reset opcode is sent.
The SDK's rcsp_bluetooth.c fills these two flags directly from support_dual_bank_update_en; missing flags are unknown, not single-bank. The SDK's lib_update_config enables BT LMP, BLE TestBox, app and UART
transports for the configured flash size, but its update_main bitcode
selects dual_bank_update_loop when support_dual_bank_update_en is true,
before considering single-bank or NOR loader paths. TestBox's state
callbacks also branch on the same flag. Merely switching transport does
not bypass the broken erase implementation. If target info unexpectedly
reports single-bank or loader required, capture the result and inspect the
specific protocol before sending anything else. Family 29 requires its
own separate UART-pull analysis, not RCSP.

### C. Temporary loader

The SDK contains ota.bin / br23loader.bin and single-bank loader paths,
but the configured dual-bank updater downloads the app with sfc_write.
Its shared helper name loader_download_process is not evidence that it
executes incoming code in RAM. TestBox's jump to the loader occurs in
the non-dual-bank path. No callable Bluetooth RAM-loading interface has
been established in the released firmware. A target reporting needLoader
is a lead to investigate, not permission to upload a loader or change
boot flags. No custom loader or write/jump commands are included in
the lab. This route remains blocked on finding an actual supported entry
point for the specific device.

### Test order

1. Read-only lab report, exact model, current and original firmware versions,
   previous successful/failed attempts. Preserve failed-update logs.
2. Offline batch feasibility and compare the fixed boot counter. If blocked,
   do not send random candidates: failed writes can reduce options.
3. Check vendor transport/loader capability from the report and SDK findings.
   Do not enter loader mode without a verified exit or recovery procedure.
4. Only after a concrete recovery route is established, test with stable
   power and a known USB recovery fallback. Verify the running firmware
   after a cold boot, then perform two successful OTA rounds (both banks).

### Special UFW generator (offline prototype)

The generator now implements the parts of method A that can be prepared
without a device: reconstruct all four flash variants and the UFW entry
table, tune application and directory CRCs with GF(2) elimination, and
check the ciphertext prefix and fixed boot fields against an exact
snapshot. It never sends Bluetooth traffic. It does not alter instructions
or borrow executable code from the vendor firmware.

Build a dedicated template, not a release file:

    python3 -I firmware-jieli/build.py --board tr2311r002 --version 116 \
      --recovery-template --out /tmp/oipc-recovery-template

This retains a dedicated 32-byte CRC tuning object with unique bookend
markers in the linked application. The firmware reads the object to retain
it but uses none of its contents. The build emits a hash-bound padding
manifest; the generator refuses a mismatched manifest. The template's
name begins RECOVERY-TEMPLATE- and the normal release collection does
not include it. CI builds all five board templates in a separate lab-only
artifact; they are not served by the installer. A template is not a recovery
package on its own.

After independently obtaining the exact physical 1 MiB snapshot and
identifying the active bank and layout, use:

    python3 -I firmware-jieli/tools/ota_recovery_generate.py \
      firmware-jieli/boards/tr2311r002 /path/to/RECOVERY-TEMPLATE-file.ufw \
      --raw-dump snapshot.bin --variant flash.bin --active-bank 2 \
      --padding-manifest /path/to/RECOVERY-TEMPLATE-file.ufw.padding.json \
      --out /tmp/panel.candidate.ufw

The output is deliberately named .candidate.ufw, and is only an offline
candidate. No output is written if the mandatory boot counter requires
an impossible 0-to-1 transition, or if the immutable application prefix
and CRC constraints cannot be satisfied. The generator also refuses
padding in the affected prefix. An explicitly supplied --padding offset
requires independent linker evidence; arbitrary FF bytes are not proof
that they are unused. Unknown legacy boot-record CRC and reserved stack
bytes, other erase regions, and actual bootability remain unverified.
A stock UFW plus history is useful for the batch checker, but is not an
exact raw dump and cannot be substituted for one in the generator.

Tests cover successful synthetic CRC tuning and repacking, unchanged
non-padding bytes and non-flash entries, immutable-prefix failure, the
factory counter blocker, bad padding, and tampered manifests. No
candidate or raw device dump is published or checked into the repository.

### Target-info decoding notes from the live RCSP report

The application command service UUID is **0x00FA** (not 0xFA00); its
write/notify characteristics are 0xFA02 and 0xFA03. The recovery lab
now allowlists 0x00FA correctly. A previous lab revision queried 0xFA00,
so its NotFoundError and missing-service listing were false negatives.
Do not use that old report to infer rescue mode or an absent app service.

The RCSP target-info attributes are defined in the pinned SDK's
JL_rcsp_protocol.h and rcsp_bluetooth.c:
- type 0: one-byte RCSP protocol version (the panel reported 0x20 / 32)
- type 5: one-byte device-version placeholder (this build returns zero)
- type 6: SDK type (the panel reported 1, BT_MATE)
- type 8: two-byte update capability (dual-bank=1, loader-required=0)
- type 9: one-byte update status (the panel reported zero)
- type 13: transmit/receive MTUs (reported 128 / 540)
- type 7: bootloader version is commented out in this SDK implementation

Therefore RCSP target-info does not reveal the actual application firmware
version for this device. Read the app's 0x8005 query over 0x00FA once the
correct service is visible. This is a read-only command.
