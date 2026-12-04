"""Lab-only patch of the pinned AC63 SDK update.a, with no vendor code checked in.

The SDK bitcode ignores page erase failures and also ignores the return of the
final boot-record write. Redirect only the dual-bank application path, not the
single-bank loader or reserve-area paths. Refuse any unexpected SDK member.
"""
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile

MEMBER = "download_loop.c.o"
SHA256 = "9447a597cf897d021d2ec5e2ed730510c404bbafe43d19051abe1d73f3e48477"


def once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"unexpected SDK IR (expected exactly one {old!r})")
    return text.replace(old, new, 1)


def patch_ir(ir):
    # The pinned vendor compiler emits readable LLVM IR; exact anchors and the
    # original bitcode hash prevent accidental edits to an unreviewed library.
    # Shared downloader: only route the application erase through the shim
    # when the write callback is our dual-bank callback.
    ir = once(ir, "tail call void @flash_erase_by_blcok_n_sector(i32 %29,",
              """%oipc_dual = icmp eq i16 (i8*, i32, i32)* %7, bitcast (i32 (i8*, i32, i32)* @oipc_ota_write to i16 (i8*, i32, i32)*)
  %oipc_erase_hdl = select i1 %oipc_dual, void (i32, i32, i32 (i32, i32)*)* @oipc_ota_erase_range, void (i32, i32, i32 (i32, i32)*)* @flash_erase_by_blcok_n_sector
  tail call void %oipc_erase_hdl(i32 %29,""")
    ir = once(ir, "define i32 @dual_bank_update_loop(i32 %type) local_unnamed_addr #0 section \".update_code\" !dbg !3285 {\nentry:\n",
              "define i32 @dual_bank_update_loop(i32 %type) local_unnamed_addr #0 section \".update_code\" !dbg !3285 {\nentry:\n  call void @oipc_ota_begin(), !dbg !4045\n")
    # Only the dual bank's app write pointer (the single-bank loader also
    # assigns sfc_write, but in another block).
    anchor = "store i32 (i8*, i32, i32)* @sfc_write, i32 (i8*, i32, i32)** %write_hdl, align 4, !dbg !3745"
    ir = once(ir, anchor, anchor.replace("@sfc_write", "@oipc_ota_write"))
    # Verify the boot record too. The SDK otherwise ignores this write.
    anchor = "  %call26.i = call i32 @sfc_write(i8* nonnull %107, i32 %add5.i, i32 32) #9, !dbg !4018\n  br label %flash_boot_info_write.exit, !dbg !4018"
    ir = once(ir, anchor, """  %call26.i = call i32 @oipc_ota_write(i8* nonnull %107, i32 %add5.i, i32 32), !dbg !4018
  %oipc_boot_ok = icmp eq i32 %call26.i, 32
  br i1 %oipc_boot_ok, label %flash_boot_info_write.exit, label %oipc_boot_failed

oipc_boot_failed:
  call fastcc void @update_stop(i8 zeroext -120) #10, !dbg !4045
  br label %_ERR_RET""")
    # Invalid active boot metadata must not be reported as a successful update.
    ir = once(ir, "br i1 %tobool, label %flash_boot_info_write.exit, label %if.then6.i310",
              "br i1 %tobool, label %oipc_boot_failed, label %if.then6.i310")
    ir = once(ir, "br label %flash_boot_info_write.exit, !dbg !3992",
              "br label %oipc_boot_failed, !dbg !3992")
    # The SDK leaves the 20 reserved bytes of the new boot record
    # uninitialized; use the packer's erased-byte convention instead.
    ir = once(ir, "  %u16Version.i = getelementptr inbounds i8, i8* %106, i32 6, !dbg !3995",
              "  call void @llvm.memset.p0i8.i32(i8* %107, i8 -1, i32 32, i32 4, i1 false), !dbg !3995\n  %u16Version.i = getelementptr inbounds i8, i8* %106, i32 6, !dbg !3995")
    # Keep the CFG's error return phi consistent with the new predecessor.
    ir = once(ir, "%ret.0.ph = phi i32 [ -1, %if.then6.i321 ]",
              "%ret.0.ph = phi i32 [ -1, %oipc_boot_failed ], [ -1, %if.then6.i321 ]")
    marker = "declare void @flash_erase_by_blcok_n_sector("
    ir = once(ir, marker, "declare void @oipc_ota_begin()\ndeclare void @oipc_ota_erase_range(i32, i32, i32 (i32, i32)*)\ndeclare i32 @oipc_ota_write(i8*, i32, i32)\n\n" + marker)
    return ir


def build_archive(sdk, tool_dir, dest):
    source = Path(sdk) / "cpu/br23/liba/update.a"
    dest = Path(dest).resolve()
    dest.parent.mkdir(parents=True, exist_ok=True)
    clang = str(Path(tool_dir) / "clang")
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        subprocess.run(["ar", "x", str(source), MEMBER], cwd=tmp, check=True)
        member = tmp / MEMBER
        if hashlib.sha256(member.read_bytes()).hexdigest() != SHA256:
            raise ValueError("SDK update.a member hash does not match reviewed version")
        ir = tmp / "download.ll"
        subprocess.run([clang, "-target", "pi32v2", "-S", "-emit-llvm", "-x", "ir",
                        str(member), "-o", str(ir)], check=True)
        ir.write_text(patch_ir(ir.read_text()))
        subprocess.run([clang, "-target", "pi32v2", "-emit-llvm", "-c", "-x", "ir",
                        str(ir), "-o", str(member)], check=True)
        shutil.copyfile(source, dest)
        subprocess.run([str(Path(tool_dir) / "lto-ar"), "rcs", str(dest), str(member)], check=True)
    return dest
