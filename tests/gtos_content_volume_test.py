#!/usr/bin/env python3
"""Test the guarded Content volume tool against real LittleFS assets."""

import hashlib
import json
import shutil
from pathlib import Path
import subprocess
import sys


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def test(root, tool, name, expected, diagnostic, *args, profile=()):
    output = root / name
    result = subprocess.run([tool, *profile, output, *args], stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)
    print(name, f"rc={result.returncode}", result.stdout, sep="\n", flush=True)
    assert result.returncode == expected and diagnostic in result.stdout
    return output


def check_read(tool, volume, name, *, data=None, diagnostic=None, profile=()):
    result = subprocess.run([tool, *profile, "--read", volume, name],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if diagnostic is None:
        assert result.returncode == 0 and result.stdout == data, (name, result.stderr)
    else:
        assert result.returncode == 1 and diagnostic in result.stderr, (name, result)
    print(f"CONTENT_VOLUME_READ {volume.name} {name} rc={result.returncode}", flush=True)


def main():
    root, tool, icu = map(Path, sys.argv[1:4])
    tool_sha = sys.argv[4]
    assert sha(tool) == tool_sha and not tool.stat().st_mode & 0o222
    asset = icu / "icudtl.dat"
    asset_sha = sha(asset)
    page = root / "index.html"
    empty = root / "empty"
    with page.open("x") as handle:
        handle.write("<!doctype html><title>GTOS</title><button>Press</button>\n")
    empty.touch(exist_ok=False)
    page_arg = f"index.html={page}"
    icu_arg = f"icudtl.dat={asset}"
    valid = test(root, tool, "assets.img", 0,
                 "CONTENT VOLUME VERIFIED assets=3 first_sector=8 sectors=32768",
                 "16", icu_arg, page_arg, f"empty={empty}")
    assert valid.stat().st_size == 4096 + 16 * 1024 * 1024
    before = sha(valid)
    large = test(root, tool, "large-blocks.img", 0,
                 "CONTENT VOLUME VERIFIED assets=3 first_sector=8 sectors=32768 block_bytes=32768",
                 "16", icu_arg, page_arg, f"empty={empty}", profile=("--large-blocks",))
    wide = test(root, tool, "128k-blocks.img", 0,
                "CONTENT VOLUME VERIFIED assets=3 first_sector=8 sectors=32768 block_bytes=131072",
                "16", icu_arg, page_arg, f"empty={empty}", profile=("--block-kib=128",))
    assert large.stat().st_size == wide.stat().st_size == valid.stat().st_size
    assert len({before, sha(large), sha(wide)}) == 3
    nested = test(root, tool, "browser-assets.img", 0,
                  "CONTENT VOLUME VERIFIED assets=5 first_sector=8 sectors=32768",
                  "16", icu_arg, f"locales/en-US.pak={page}", f"locales/zh-CN.pak={empty}",
                  f"resources/browser/index.html={page}", f"{'a' * 250}/{'b' * 251}={empty}")
    assert nested.stat().st_size == valid.stat().st_size
    for image, profile in ((valid, ()), (large, ("--large-blocks",)),
                           (wide, ("--block-kib=128",)), (nested, ())):
        digest = sha(image)
        image.chmod(0o444)
        name = "resources/browser/index.html" if image == nested else "index.html"
        check_read(tool, image, name, data=page.read_bytes(), profile=profile)
        check_read(tool, image, "icudtl.dat", data=asset.read_bytes(), profile=profile)
        if image != nested:
            check_read(tool, image, "empty", data=b"", profile=profile)
        check_read(tool, image, "chromium-profile/Local State",
                   diagnostic=b"cannot read asset", profile=profile)
        assert sha(image) == digest
    split = ("--large-blocks", "--split-profile")
    profile_image = test(root, tool, "split.img", 0,
                         "CHROMIUM PROFILE VOLUME VERIFIED first_sector=32776 sectors=131072",
                         "16", icu_arg, page_arg, f"empty={empty}", profile=split)
    asset_bytes = large.stat().st_size
    assert profile_image.stat().st_size == asset_bytes + 64 * 1024 * 1024
    with profile_image.open("rb") as stream:
        assert stream.read(asset_bytes) == large.read_bytes()
    profile_image.chmod(0o444)
    split_digest = sha(profile_image)
    check_read(tool, profile_image, "index.html", data=page.read_bytes(), profile=split)
    check_read(tool, profile_image, "chromium-profile/Local State",
               diagnostic=b"cannot read asset", profile=split)
    check_read(tool, profile_image, "index.html", diagnostic=b"cannot mount", profile=split[:1])
    check_read(tool, large, "index.html", diagnostic=b"invalid volume size", profile=split)
    assert sha(profile_image) == split_digest
    for relative in ("chromium-profile", "chromium-profile/Local State"):
        assert not test(root, tool, "reserved-profile.img", 1, "profile path is reserved",
                        "16", f"{relative}={page}", profile=split).exists()

    # Supply a separate populated tail to make profile extraction observable.
    seed = test(root, tool, "seeded-profile.img", 0, "CONTENT VOLUME VERIFIED assets=1",
                "64", f"chromium-profile/Local State={page}", profile=split[:1])
    combined = root / "split-with-profile.img"
    with combined.open("xb") as image, large.open("rb") as assets, seed.open("rb") as tail:
        shutil.copyfileobj(assets, image)
        tail.seek(4096)
        shutil.copyfileobj(tail, image)
    check_read(tool, combined, "chromium-profile/Local State", data=page.read_bytes(), profile=split)
    check_read(tool, combined, "index.html", data=page.read_bytes(), profile=split)
    small_flag = "--profile-block-kib=4"
    mixed = (*split, small_flag)
    assert not test(root, tool, "no-split.img", 2, "requires --split-profile",
                    "16", page_arg, profile=(small_flag,)).exists()
    mixed_image = test(root, tool, "small-profile.img", 0,
                       "CHROMIUM PROFILE VOLUME VERIFIED first_sector=32776 sectors=131072 block_bytes=4096",
                       "16", icu_arg, page_arg, f"empty={empty}", profile=mixed)
    assert mixed_image.stat().st_size == profile_image.stat().st_size
    with mixed_image.open("rb") as stream:
        assert stream.read(asset_bytes) == large.read_bytes()
    check_read(tool, mixed_image, "chromium-profile/Local State",
               diagnostic=b"cannot read asset", profile=mixed)
    check_read(tool, mixed_image, "chromium-profile/Local State",
               diagnostic=b"cannot mount", profile=split)
    small_seed = test(root, tool, "seeded-small-profile.img", 0, "CONTENT VOLUME VERIFIED assets=1",
                      "64", f"chromium-profile/Local State={page}")
    mixed_populated = root / "small-profile-with-data.img"
    with mixed_populated.open("xb") as image, large.open("rb") as assets, small_seed.open("rb") as tail:
        shutil.copyfileobj(assets, image)
        tail.seek(4096)
        shutil.copyfileobj(tail, image)
    digest = sha(mixed_populated)
    check_read(tool, mixed_populated, "chromium-profile/Local State", data=page.read_bytes(), profile=mixed)
    check_read(tool, mixed_populated, "icudtl.dat", data=asset.read_bytes(), profile=mixed)
    assert sha(mixed_populated) == digest
    check_read(tool, valid, "../index.html", diagnostic=b"invalid asset name")
    check_read(tool, large, "index.html", diagnostic=b"cannot mount")
    assert sha(valid) == before
    test(root, tool, "assets.img", 1, "cannot create fresh image", "16", page_arg)
    assert sha(valid) == before
    assert not test(root, tool, "duplicate.img", 1, "duplicate asset name",
                    "16", page_arg, f"index.html={empty}").exists()
    assert not test(root, tool, "escape.img", 1, "invalid asset name",
                    "16", f"../escape={page}").exists()
    for label, relative in (("nested-escape", "locales/../escape"),
                            ("empty-part", "locales//en-US.pak"),
                            ("absolute", "/locales/en-US.pak"),
                            ("directory-only", "locales/"),
                            ("backslash", r"locales\en-US.pak"),
                            ("long-part", "locales/" + "x" * 256)):
        assert not test(root, tool, label + ".img", 1, "invalid asset name",
                        "16", f"{relative}={page}").exists()
    assert not test(root, tool, "long-path.img", 1, "asset path too long",
                    "16", f"{'a' * 250}/{'b' * 252}={page}").exists()
    for index, files in enumerate(((f"locales={page}", f"locales/en-US.pak={empty}"),
                                   (f"locales/en-US.pak={empty}", f"locales={page}"))):
        assert not test(root, tool, f"conflict-{index}.img", 1, "asset file conflicts with directory",
                        "16", *files).exists()
    assert not test(root, tool, "missing.img", 1, "expected a readable regular input",
                    "16", f"missing={root / 'absent'}").exists()
    assert not test(root, tool, "bad-size.img", 1, "invalid volume size",
                    "0", page_arg).exists()
    assert test(root, tool, "too-small.img", 1, "cannot write asset",
                "1", icu_arg).is_file()
    assert sha(tool) == tool_sha and sha(asset) == asset_sha

    result = {
        "path": str(valid), "bytes": valid.stat().st_size, "sha256": before,
        "icu_sha256": asset_sha, "icu_bytes": asset.stat().st_size,
        "asset_dir": "/content", "first_sector": 8, "sector_count": 32768,
    }
    with (root / "identity.json").open("x") as handle:
        json.dump(result, handle, indent=2)
    print("CONTENT_VOLUME_TEST_PASS", json.dumps(result))


if __name__ == "__main__":
    main()
