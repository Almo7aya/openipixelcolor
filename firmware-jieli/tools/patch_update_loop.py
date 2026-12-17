"""Point the dual-bank updater at oipc_ota_erase_range / write / boot-record fixes.

The SDK ships download_loop.c.o as bitcode. --wrap=sfc_erase does not intercept
those calls. write_hdl -> oipc_ota_write (volatile RAM, WP cleared at begin);
norflash_write / origin_read from that path hang before 0xe5 on this panel.
"""
import hashlib
import shutil
import subprocess
import tempfile
from pathlib import Path

MEMBER = "download_loop.c.o"
SHA256 = "9447a597cf897d021d2ec5e2ed730510c404bbafe43d19051abe1d73f3e48477"


def once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"unexpected SDK IR (expected exactly one {old!r})")
    return text.replace(old, new, 1)


def patch_ir(ir):
    # Sector RMW erase on the dual-bank app path; writes via RAM oipc_ota_write.
    ir = once(
        ir,
        "tail call void @flash_erase_by_blcok_n_sector(i32 %29,",
        "tail call void @oipc_ota_erase_range(i32 %29,",
    )
    ir = once(
        ir,
        'define i32 @dual_bank_update_loop(i32 %type) local_unnamed_addr #0 section ".update_code" !dbg !3285 {\nentry:\n',
        'define i32 @dual_bank_update_loop(i32 %type) local_unnamed_addr #0 section ".update_code" !dbg !3285 {\nentry:\n'
        "  call void @oipc_ota_begin(), !dbg !4045\n",
    )
    ir = once(
        ir,
        "store i32 (i8*, i32, i32)* @sfc_write, i32 (i8*, i32, i32)** %write_hdl, align 4, !dbg !3745",
        "store i32 (i8*, i32, i32)* @oipc_ota_write, i32 (i8*, i32, i32)** %write_hdl, align 4, !dbg !3745",
    )
    # Tag the three -125 sites: enter=-121, data=-122, exit=-123 (u8 0x87/0x86/0x85).
    ir = once(
        ir,
        "call fastcc void @update_stop(i8 zeroext -125) #9, !dbg !3817",
        "call fastcc void @update_stop(i8 zeroext -121) #9, !dbg !3817",
    )
    ir = once(
        ir,
        "call fastcc void @update_stop(i8 zeroext -125) #9, !dbg !3829",
        "call fastcc void @update_stop(i8 zeroext -122) #9, !dbg !3829",
    )
    ir = once(
        ir,
        "call fastcc void @update_stop(i8 zeroext -125) #9, !dbg !3850",
        "call fastcc void @update_stop(i8 zeroext -123) #9, !dbg !3850",
    )
    # SDK leaves 20 reserved bytes of the new boot record uninitialized.
    ir = once(
        ir,
        "  %u16Version.i = getelementptr inbounds i8, i8* %106, i32 6, !dbg !3995",
        "  call void @llvm.memset.p0i8.i32(i8* %107, i8 -1, i32 32, i32 4, i1 false), "
        "!dbg !3995\n"
        "  %u16Version.i = getelementptr inbounds i8, i8* %106, i32 6, !dbg !3995",
    )
    # Fail closed if the boot-record write returns short.
    ir = once(
        ir,
        "  %call26.i = call i32 @sfc_write(i8* nonnull %107, i32 %add5.i, i32 32) #9, "
        "!dbg !4018\n  br label %flash_boot_info_write.exit, !dbg !4018",
        "  %call26.i = call i32 @sfc_write(i8* nonnull %107, i32 %add5.i, i32 32) #9, "
        "!dbg !4018\n"
        "  %oipc_boot_ok = icmp eq i32 %call26.i, 32\n"
        "  br i1 %oipc_boot_ok, label %flash_boot_info_write.exit, label %oipc_boot_failed\n"
        "\n"
        "oipc_boot_failed:\n"
        "  call fastcc void @update_stop(i8 zeroext -120) #10, !dbg !4045\n"
        "  br label %_ERR_RET",
    )
    ir = once(
        ir,
        "br i1 %tobool, label %flash_boot_info_write.exit, label %if.then6.i310",
        "br i1 %tobool, label %oipc_boot_failed, label %if.then6.i310",
    )
    ir = once(
        ir,
        "br label %flash_boot_info_write.exit, !dbg !3992",
        "br label %oipc_boot_failed, !dbg !3992",
    )
    ir = once(
        ir,
        "%ret.0.ph = phi i32 [ -1, %if.then6.i321 ]",
        "%ret.0.ph = phi i32 [ -1, %oipc_boot_failed ], [ -1, %if.then6.i321 ]",
    )
    marker = "declare void @flash_erase_by_blcok_n_sector("
    ir = once(
        ir,
        marker,
        "declare void @oipc_ota_begin()\n"
        "declare void @oipc_ota_erase_range(i32, i32, i32 (i32, i32)*)\n"
        "declare i32 @oipc_ota_write(i8*, i32, i32)\n\n"
        + marker,
    )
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
        digest = hashlib.sha256(member.read_bytes()).hexdigest()
        if digest != SHA256:
            raise ValueError(f"SDK update.a member hash {digest} does not match the reviewed file")
        ir = tmp / "download.ll"
        subprocess.run(
            [clang, "-target", "pi32v2", "-S", "-emit-llvm", "-x", "ir", str(member), "-o", str(ir)],
            check=True,
        )
        ir.write_text(patch_ir(ir.read_text()))
        subprocess.run(
            [clang, "-target", "pi32v2", "-emit-llvm", "-c", "-x", "ir", str(ir), "-o", str(member)],
            check=True,
        )
        shutil.copyfile(source, dest)
        subprocess.run([str(Path(tool_dir) / "lto-ar"), "rcs", str(dest), str(member)], check=True)
    return dest
