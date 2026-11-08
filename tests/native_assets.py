#!/usr/bin/env python3
"""Run with UTILITY [ORIGINAL_GAME [REFERENCE_MANIFEST [SETUP_EXE]]]."""

import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


ORIGINAL_EXE_SHA256 = "aa91bd3b6d5ef81d82e4748c14e18a260e6090998b1ad3698dbd7a34ebb0c3b4"


def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            result.update(block)
    return result.hexdigest()


def files(root):
    return {p.relative_to(root).as_posix(): p for p in root.rglob("*") if p.is_file()}


def manifest_text(root):
    return "".join(f"{digest(path)}  {name}\n" for name, path in sorted(files(root).items()))


def snapshot(root):
    return {p.relative_to(root).as_posix(): (p.stat().st_size, p.stat().st_mtime_ns)
            for p in root.rglob("*")}


def main():
    assert 2 <= len(sys.argv) <= 5, __doc__
    utility = Path(sys.argv[1]).resolve()
    optional = [Path(arg).resolve() if arg else None for arg in sys.argv[2:]]
    game_arg, reference, setup = (optional + [None] * 3)[:3]
    assert utility.is_file(), utility

    with tempfile.TemporaryDirectory(prefix="supercan-assets-tests-") as temporary:
        work = Path(temporary)

        def run(*args, ok=True):
            command = [str(utility), *map(str, args)]
            result = subprocess.run(command, cwd=work, capture_output=True, text=True,
                                    timeout=300)
            assert (result.returncode == 0) == ok, (
                command, result.returncode, result.stdout, result.stderr)
            return result.stdout

        def failed_import(source, destination, manifest, *args):
            before = set(destination.parent.iterdir())
            run("import", source, destination, manifest, *args, ok=False)
            assert not destination.exists() and not destination.is_symlink(), destination
            assert set(destination.parent.iterdir()) == before, "import leaked staging files"

        root = work / "synthetic"
        for name, content in {"Data/blob.bin": b"\x00\x01native assets\xff",
                              "Video/clip.bin": b"video fixture\n",
                              "User/settings.txt": b"volume=3\n",
                              "root file.txt": b"portable spaces\n"}.items():
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
        manifest = work / "synthetic.sha256"
        run("inventory", root, manifest)
        expected = manifest_text(root)
        assert manifest.read_text() == expected, "inventory differs from independent SHA256"
        repeat = work / "repeat.sha256"
        run("inventory", root, repeat)
        assert repeat.read_bytes() == manifest.read_bytes(), "nondeterministic inventory"
        run("verify", root, manifest)

        blob = root / "Data/blob.bin"
        original_blob = blob.read_bytes()
        blob.write_bytes(b"X" + original_blob[1:])
        run("verify", root, manifest, ok=False)  # Same length, different actual content.
        blob.write_bytes(original_blob)
        blob.unlink()
        run("verify", root, manifest, ok=False)
        blob.write_bytes(original_blob)
        extra = root / "Data/extra.bin"
        extra.write_bytes(b"not in manifest")
        run("verify", root, manifest, ok=False)
        extra.unlink()

        lines = expected.splitlines(keepends=True)
        bad_manifest = work / "bad.sha256"
        hash_value, _, first_name = lines[0].rstrip("\n").partition("  ")
        escape = work / "escape.bin"
        escape.write_bytes(b"outside root")
        malformed = ["".join(lines[1:]), expected + lines[0],
                     "z" * 64 + lines[0][64:] + "".join(lines[1:]),
                     f"{digest(escape)}  ../escape.bin\n" + expected]
        for unsafe in ("../Data/blob.bin", "/Data/blob.bin", "C:/Data/blob.bin",
                       "Data\\blob.bin", "./Data/blob.bin", "Data/../Data/blob.bin",
                       "Data//blob.bin"):
            malformed.append(f"{hash_value}  {unsafe}\n" + "".join(lines[1:]))
        malformed.append(expected + f"{hash_value}  {first_name.upper()}\n")
        for text in malformed:
            bad_manifest.write_text(text)
            run("verify", root, bad_manifest, ok=False)
        assert escape.read_bytes() == b"outside root"

        link = root / "Data/link.bin"
        link.symlink_to(escape)
        run("inventory", root, work / "links.sha256", ok=False)
        run("verify", root, manifest, ok=False)
        link.unlink()
        link.symlink_to(root / "Video", target_is_directory=True)
        run("inventory", root, work / "links.sha256", ok=False)
        run("verify", root, manifest, ok=False)
        link.unlink()
        linked_root = work / "linked-root"
        linked_root.symlink_to(root, target_is_directory=True)
        run("inventory", linked_root, work / "links.sha256", ok=False)
        run("verify", linked_root, manifest, ok=False)

        for name in ("bad:name.bin", "bad\\name.bin", "bad?name.bin"):
            unsafe = root / name
            unsafe.write_bytes(b"unsafe filename")
            run("inventory", root, work / "unsafe.sha256", ok=False)
            unsafe.unlink()
        collision = root / "Data/BLOB.bin"
        collision.write_bytes(original_blob)
        run("inventory", root, work / "collision.sha256", ok=False)
        bad_manifest.write_text(manifest_text(root))
        run("verify", root, bad_manifest, ok=False)
        collision.unlink()
        run("verify", root, manifest)

        (root / "supercan.exe").write_bytes(b"not the original executable")
        manifest.unlink()
        run("inventory", root, manifest)
        failed_import(root, work / "unrecognized", manifest)
        before = snapshot(root)
        failed_import(root, root / "overlap", manifest)
        run("import", root, root, manifest, ok=False)
        assert snapshot(root) == before, "overlap changed the source"
        existing = work / "existing"
        existing.mkdir()
        sentinel = existing / "keep.txt"
        sentinel.write_bytes(b"do not overwrite")
        before = snapshot(existing)
        run("import", root, existing, manifest, ok=False)
        assert snapshot(existing) == before and sentinel.read_bytes() == b"do not overwrite"

        if game_arg and game_arg.is_dir() and reference and reference.is_file():
            game = next((p for p in (game_arg, game_arg / "Game", game_arg / "SuperCan/Game")
                         if (p / "supercan.exe").is_file()), None)
            assert game is not None, f"no Game directory in {game_arg}"
            source_before = snapshot(game)
            reference_before = reference.read_bytes()
            assert digest(game / "supercan.exe") == ORIGINAL_EXE_SHA256
            inspection = run("inspect", game)
            assert ORIGINAL_EXE_SHA256 in inspection, inspection
            assert "source-kind=game-directory" in inspection, inspection
            assert "recognized-main=yes" in inspection and "Windows-MZ" in inspection, inspection
            run("verify", game, reference)
            reference_lines = reference.read_text().splitlines(keepends=True)
            entries = {}
            for line in reference_lines:
                assert line[64:66] == "  ", line
                entries[line[66:].rstrip("\n")] = line[:64]
            selected = {name: value for name, value in entries.items()
                        if name.split("/")[0] in {"Data", "Video", "User"}
                        or ("/" not in name and Path(name).suffix.lower() in {".wdl", ".wdf"})}
            assert selected and "Data/editor_v0.gen" in selected
            destination = work / "imported"
            siblings_before = set(work.iterdir())
            run("import", game_arg, destination, reference)
            assert set(work.iterdir()) == siblings_before | {destination}, "staging leaked"
            imported = files(destination)
            assert set(imported) == set(selected), (set(imported) ^ set(selected))
            for name, path in imported.items():
                assert digest(path) == selected[name], name
                assert path.suffix.lower() not in {".exe", ".dll", ".msi"}, name
                assert not path.is_symlink(), path
            before = snapshot(destination)
            run("import", game_arg, destination, reference, ok=False)
            assert snapshot(destination) == before, "existing import was overwritten"
            omitted = work / "omitted.sha256"
            omitted.write_text("".join(line for line in reference_lines
                                       if line[66:].rstrip("\n") != "Data/editor_v0.gen"))
            failed_import(game_arg, work / "omitted-assets", omitted)
            assert "acknex.dll" in entries
            mismatch = work / "mismatch.sha256"
            mismatch.write_text("".join(
                "0" * 64 + line[64:] if line[66:].rstrip("\n") == "acknex.dll" else line
                for line in reference_lines))
            failed_import(game_arg, work / "mismatched-windows-file", mismatch)
            assert snapshot(game) == source_before, "original Game was modified"
            assert reference.read_bytes() == reference_before, "original reference was modified"
            shutil.rmtree(destination)
            print("original Game integration passed")
        else:
            print("original Game integration skipped (Game and reference not provided)")

        if setup and setup.is_file() and reference and reference.is_file():
            extractor = work / "failing-extractor"
            marker = work / "extractor-invocation"
            marker.write_text("not called")
            extractor.write_text(
                f"#!{sys.executable}\n"
                "import pathlib, sys\n"
                "output = pathlib.Path(sys.argv[sys.argv.index('--output-dir') + 1])\n"
                "output.mkdir(parents=True, exist_ok=True)\n"
                "(output / 'partial-extraction').write_text('failure fixture')\n"
                f"pathlib.Path({str(marker)!r}).write_text('called')\n"
                "raise SystemExit(23)\n")
            extractor.chmod(0o755)
            setup_before = (setup.stat().st_size, setup.stat().st_mtime_ns)
            failed_import(setup, work / "failed-extraction", reference,
                          "--extractor", extractor)
            assert marker.read_text() == "called", "import did not invoke the extractor"
            assert (setup.stat().st_size, setup.stat().st_mtime_ns) == setup_before
            print("extractor failure transaction passed")
        else:
            print("extractor failure integration skipped (setup and reference not provided)")
        repo = Path(__file__).resolve().parents[1]
        setup_reference = repo / "docs/manifests/game-setup.sha256"
        extractor_candidates = [
            os.environ.get("SUPERCAN_INNOEXTRACT"),
            str(repo / "analysis/tools/innoextract/usr/bin/innoextract"),
            shutil.which("innoextract"),
        ]
        real_extractor = next((Path(p).resolve() for p in extractor_candidates
                               if p and Path(p).is_file()), None)
        if setup and setup.is_file() and setup_reference.is_file() and real_extractor:
            original_before = (setup.stat().st_size, setup.stat().st_mtime_ns)
            reference_before = setup_reference.read_bytes()
            temporary_setup = work / "setup.exe"
            shutil.copyfile(setup, temporary_setup)
            outside = work / "outside-sentinel"
            outside.mkdir()
            (outside / "keep.bin").write_bytes(b"outside must remain untouched")
            outside_before = snapshot(outside)
            outside_hash = digest(outside / "keep.bin")
            wrapper = work / "replacing-extractor"
            wrapper.write_text(
                f"#!{sys.executable}\n"
                "import os, pathlib, sys\n"
                f"source = pathlib.Path({str(temporary_setup)!r})\n"
                "replacement = source.with_suffix('.replacement')\n"
                "replacement.write_bytes(b'invalid replacement installer\\n')\n"
                "replacement.replace(source)\n"
                f"os.execv({str(real_extractor)!r}, "
                f"[{str(real_extractor)!r}, *sys.argv[1:]])\n")
            wrapper.chmod(0o755)
            destination = work / "setup-imported"
            siblings_before = set(work.iterdir())
            run("import", temporary_setup, destination, setup_reference,
                "--extractor", wrapper)
            assert temporary_setup.read_bytes() == b"invalid replacement installer\n"
            assert set(work.iterdir()) == siblings_before | {destination}, "staging leaked"
            entries = {line[66:]: line[:64]
                       for line in setup_reference.read_text().splitlines()}
            selected = {name: value for name, value in entries.items()
                        if name.split("/")[0] in {"Data", "Video", "User"}
                        or ("/" not in name and Path(name).suffix.lower() in {".wdl", ".wdf"})}
            imported = files(destination)
            assert selected and set(imported) == set(selected), set(imported) ^ set(selected)
            assert all(not p.is_symlink() for p in destination.rglob("*"))
            for name, path in imported.items():
                assert digest(path) == selected[name], name
                assert path.suffix.lower() not in {".exe", ".dll", ".msi"}, name
            assert snapshot(outside) == outside_before
            assert digest(outside / "keep.bin") == outside_hash
            assert (setup.stat().st_size, setup.stat().st_mtime_ns) == original_before
            assert setup_reference.read_bytes() == reference_before
            shutil.rmtree(destination)
            print("real extractor source replacement regression passed")
        else:
            print("source replacement integration skipped (setup, setup reference, or extractor absent)")
        print("synthetic native asset boundaries passed")


if __name__ == "__main__":
    main()
