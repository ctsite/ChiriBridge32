#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Release files, the update source and the install page's files (standard library only).

  release.py assets --version 0.3.0 --build-dir ~/esp/build/chiribridge32/esp32s3 --out dist
      Copy the build's flash parts out of an ESP-IDF build directory under
      their release names (docs/firmware-update.md#release-files), plus
      chiribridge32-<version>-<build>-flasher-args.json: ESP-IDF's
      flasher_args.json with the file names replaced by the release names,
      and chiribridge32-<version>-<build>-factory.bin: every part merged
      into one image from flash offset 0, gaps filled with 0xFF, for a first
      install with esptool. The factory image covers nvs, so it erases the
      settings. The app must be the given version and signed with the
      project's key: its signature is checked against config/certs/.

  release.py release-json --version 0.3.0 --assets DIR --notes FILE
                          --base-url https://example.org/firmware/ --out DIR/release.json
      The small file bridges read to find updates: a release in the shape of
      GitHub's API with the tag, the notes and the app image of every build
      in DIR, each at <base-url><file name>.

  release.py sums --version 0.3.0 --assets DIR
      SHA256SUMS of the release's files, as sha256sum writes it.

  release.py fetch --source https://example.org/0.3.0/release.json --out DIR
      The files of the release that release.json names, from the folder its
      images are in, compared with the release's SHA256SUMS.

  release.py site --assets DIR --base-url https://example.org/firmware/ --out public/firmware
                  [--list release.json] [--list beta.json] [--no-installer]
      A release for the website (tools/pages.py), from its files. Under
      <out>/<version>/ the app image, and with it <out>/release.json, where
      bridges look for updates: the release's own, with the addresses of the
      images on the site. Then for the install page every flash part, the
      factory images and <out>/manifest-<build>.json for each build, ESP Web
      Tools' manifest, which lists the separate parts (never the factory
      image, so an install that keeps the data leaves nvs alone). One
      manifest for each build, because the installer knows a board's chip
      only, not the board.

  release.py newer A B
      Whether version A is newer than B, as bridges order versions: exit 0
      if it is, 1 if not.

Nothing about a board is written down here. Its build name, chip and flash
size come from the build directory, and every image is checked against them.
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import sys
import urllib.error
import urllib.request
import zlib

PROJECT = "chiribridge32"
SUMS = "SHA256SUMS"
# esp_chip_id_t, and ESP Web Tools' name for the chip.
CHIPS = {"esp32s3": (0x0009, "ESP32-S3")}

# flasher_args.json role -> release file suffix. The app has none: its name
# is the one bridges look for, fixed from the first release.
ROLES = (
    ("bootloader", "-bootloader"),
    ("partition-table", "-partition-table"),
    ("otadata", "-ota-data-initial"),
    ("app", ""),
)

# The manifest's name. ESP Web Tools offers an install as an update (no
# erase, settings kept) only when the bridge reports this firmware name over
# Improv Serial (CONFIG_CHB_FIRMWARE_NAME; `assets` checks the build's).
FIRMWARE_NAME = "ChiriBridge32"
# The installer waits this long after flashing for the first boot to answer
# Improv. A first boot makes the pairing codes, so give it time.
IMPROV_WAIT_S = 30

BUILD_RE = re.compile(r"^[a-z0-9]+(-[a-z0-9]+)*$")
VERSION_RE = re.compile(r"^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.]+)?$")
APP_DESC_MAGIC = 0xABCD5432
SIZES = {"1MB": 1, "2MB": 2, "4MB": 4, "8MB": 8, "16MB": 16}
# A signed image: the unsigned one, padded to a multiple of 4 KB, and a sector
# that starts with a signature block of Secure Boot V2 (RSA-3072): 0xE7 0x02,
# the image's SHA-256, the public key, the signature and a CRC.
SECTOR, BLOCK, RSA = 4096, 1216, 384
# The hash of the project's public key, as every build carries it.
KEY_DIGEST = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                          "config", "certs", "signing_key_rsa3072_digest.bin")


class Error(Exception):
    pass


def file_name(version, build, suffix, ext=".bin"):
    return "%s-%s-%s%s%s" % (PROJECT, version, build, suffix, ext)


def app_name(version, build):
    return file_name(version, build, "")


def flasher_args_name(version, build):
    return file_name(version, build, "-flasher-args", ".json")


def factory_name(version, build):
    return file_name(version, build, "-factory")


def check_version(version):
    if not VERSION_RE.match(version or ""):
        raise Error("%r is not a version like 0.1.0" % version)


def order(version):
    """What sorts versions as bridges do (chb_version_compare): the numbers,
    then a release after its betas, which go part by part, numbers by value
    and before words, a shorter one first."""
    check_version(version)
    core, _, pre = version.partition("-")
    return ([int(n) for n in core.split(".")], not pre,
            [(0, int(x), "") if x.isdigit() else (1, 0, x) for x in pre.split(".")] if pre else [])


def load_json(path):
    try:
        with open(path, "r", encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError) as e:
        raise Error("%s: %s" % (path, e))


def write_json(path, data):
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=2, ensure_ascii=False)
        f.write("\n")
    os.replace(tmp, path)


def parse_offset(value, where):
    try:
        return int(value, 0) if isinstance(value, str) else int(value)
    except ValueError:
        raise Error("%s: bad offset %r" % (where, value))


def app_desc(path):
    """(project name, version) from an app image."""
    with open(path, "rb") as f:
        head = f.read(0x70)
    if len(head) < 0x70 or head[0] != 0xE9:
        raise Error("%s: not an ESP image (no 0xE9 magic)" % path)
    if int.from_bytes(head[0x20:0x24], "little") != APP_DESC_MAGIC:
        raise Error("%s: not an app image" % path)

    def text(raw):
        return raw.split(b"\0", 1)[0].decode("ascii", "replace")

    # esp_app_desc_t: magic, secure_version, 2 reserved words, version[32], project_name[32]
    return text(head[0x50:0x70]), text(head[0x30:0x50])


def pss_ok(digest, signature, n, e):
    """RSA-PSS with SHA-256 and a salt of 32 bytes (RFC 8017, 9.1.2)."""
    if signature >= n:
        return False
    em = pow(signature, e, n).to_bytes(RSA, "big")
    masked, h, end = em[:RSA - 33], em[RSA - 33:RSA - 1], em[-1]
    if end != 0xBC or masked[0] & 0x80:
        return False
    mask = b"".join(hashlib.sha256(h + i.to_bytes(4, "big")).digest() for i in range(len(masked) // 32 + 1))
    db = bytearray(a ^ b for a, b in zip(masked, mask))
    db[0] &= 0x7F
    if any(db[:-33]) or db[-33] != 1:
        return False
    return hashlib.sha256(bytes(8) + digest + bytes(db[-32:])).digest() == h


def signed_with(image, key_digest):
    """Whether a signed app image's signature is by the owner of a public key."""
    data, block = image[:-SECTOR], image[-SECTOR:][:BLOCK]
    if len(image) % SECTOR or len(image) < 2 * SECTOR or block[:2] != b"\xe7\x02":
        return False
    if zlib.crc32(block[:1196]) != int.from_bytes(block[1196:1200], "little"):
        return False
    digest = hashlib.sha256(data).digest()
    if block[4:36] != digest or hashlib.sha256(block[36:812]).digest() != key_digest:
        return False
    n = int.from_bytes(block[36:36 + RSA], "little")
    e = int.from_bytes(block[420:424], "little")
    return pss_ok(digest, int.from_bytes(block[812:812 + RSA], "little"), n, e)


def check_app(path, version):
    """The app is this project's, this version, and signed by the project."""
    project, found = app_desc(path)
    if project != PROJECT or found != version:
        raise Error("%s: is %s %s, expected %s %s" % (path, project, found, PROJECT, version))
    with open(path, "rb") as f:
        image = f.read()
    with open(KEY_DIGEST, "rb") as f:
        key = f.read()
    # Bridges know this key and take no other for an official version.
    if not signed_with(image, key):
        raise Error("%s: isn't signed with the project's key" % path)


def header_flash_mb(path):
    """The flash size in MB from an image's header."""
    with open(path, "rb") as f:
        head = f.read(4)
    if len(head) < 4 or head[0] != 0xE9 or head[3] >> 4 > 5:
        raise Error("%s: no flash size in its header" % path)
    return 1 << (head[3] >> 4)


def check_image(path, role, chip):
    with open(path, "rb") as f:
        head = f.read(0x30)
    if len(head) < 0x30 or head[0] != 0xE9:
        raise Error("%s: not an ESP image (no 0xE9 magic)" % path)
    found = head[12] | head[13] << 8
    if found != CHIPS[chip][0]:
        raise Error("%s: image is for chip ID %d, expected %d (%s)" % (path, found, CHIPS[chip][0], chip))
    is_app = int.from_bytes(head[0x20:0x24], "little") == APP_DESC_MAGIC
    if is_app != (role == "app"):
        raise Error("%s: expected %s image" % (path, "an app" if role == "app" else "a bootloader"))


def check_partition_table(path):
    with open(path, "rb") as f:
        if f.read(2) != b"\xaa\x50":
            raise Error("%s: not a partition table" % path)


def read_parts(args, base, where):
    """[(role, offset, path)] from a flasher_args.json, sorted by offset."""
    parts = []
    for role, _ in ROLES:
        entry = args.get(role)
        if not isinstance(entry, dict) or "offset" not in entry or "file" not in entry:
            raise Error("%s: no %r entry" % (where, role))
        if str(entry.get("encrypted", "false")).lower() != "false":
            raise Error("%s: %s is encrypted" % (where, role))
        path = os.path.normpath(os.path.join(base, entry["file"]))
        if not os.path.isfile(path):
            raise Error("%s: %s file missing: %s" % (where, role, path))
        parts.append((role, parse_offset(entry["offset"], where), path))
    named = {os.path.normpath(os.path.join(base, f)) for f in (args.get("flash_files") or {}).values()}
    extra = sorted(named - {p for _, _, p in parts})
    if extra:
        raise Error("%s: flash_files has parts the release doesn't name: %s" % (where, ", ".join(extra)))
    found = (args.get("extra_esptool_args") or {}).get("chip")
    if found not in CHIPS:
        raise Error("%s: built for %r, which no release is made for yet" % (where, found))
    size = (args.get("flash_settings") or {}).get("flash_size", "")
    # A signed app's header can't be rewritten, so esptool is told to keep the
    # size; the bootloader's header has the one the build is for.
    mb = header_flash_mb([p for r, _, p in parts if r == "bootloader"][0])
    if size != "keep" and SIZES.get(size) != mb:
        raise Error("%s: flash_size %r, but the bootloader says %d MB" % (where, size, mb))
    parts.sort(key=lambda p: p[1])
    for (role, off, path), nxt in zip(parts, parts[1:] + [(None, mb << 20, None)]):
        end = off + os.path.getsize(path)
        if end > nxt[1]:
            raise Error("%s: %s (0x%x-0x%x) runs into %s at 0x%x"
                        % (where, role, off, end, nxt[0] or "the end of flash", nxt[1]))
    for role, _, path in parts:
        if role == "partition-table":
            check_partition_table(path)
        elif role != "otadata":
            check_image(path, role, found)
    return parts


def write_factory(parts, dest):
    end = max(off + os.path.getsize(path) for _, off, path in parts)
    image = bytearray(b"\xff" * end)
    for _, off, path in parts:
        with open(path, "rb") as f:
            data = f.read()
        image[off:off + len(data)] = data
    tmp = dest + ".tmp"
    with open(tmp, "wb") as f:
        f.write(image)
    os.replace(tmp, dest)
    print("wrote %s (%d bytes, from 0x0)" % (dest, end))


def check_official(build_dir):
    """A build with changed options is somebody's own, not a release."""
    path = os.path.join(build_dir, "chb_config", "chb_config_gen.h")
    try:
        with open(path, "r", encoding="utf-8") as f:
            text = f.read()
    except OSError as e:
        raise Error("%s: %s" % (path, e))
    m = re.search(r'#define CHB_CFG_CHANGED "([^"]*)"', text)
    if not m or m.group(1):
        raise Error("%s: build options were changed (%s); not for a release" % (build_dir, m.group(1) if m else "?"))


def cmd_assets(opts):
    version = opts.version
    check_version(version)
    config = load_json(os.path.join(opts.build_dir, "config", "sdkconfig.json"))
    build = config.get("CHB_OTA_BUILD") or config.get("IDF_TARGET") or ""
    if not BUILD_RE.match(build):
        raise Error("%s: the build's name is %r" % (opts.build_dir, build))
    if config.get("CHB_TEST_CLOUD") or config.get("ETH_USE_OPENETH"):
        raise Error("%s: a build for the emulator; not for a release" % opts.build_dir)
    if config.get("CHB_FIRMWARE_NAME") != FIRMWARE_NAME:
        raise Error("%s: CONFIG_CHB_FIRMWARE_NAME is %r; the installer's manifest says %r"
                    % (opts.build_dir, config.get("CHB_FIRMWARE_NAME"), FIRMWARE_NAME))
    check_official(opts.build_dir)
    src = os.path.join(opts.build_dir, "flasher_args.json")
    args = load_json(src)
    parts = read_parts(args, opts.build_dir, src)
    if args["extra_esptool_args"]["chip"] != config.get("IDF_TARGET"):
        raise Error("%s: the flasher arguments and the configuration are for different chips" % opts.build_dir)
    app = [p for r, _, p in parts if r == "app"][0]
    if "unsigned" in os.path.basename(app):
        raise Error("%s: the app part is the unsigned image" % src)
    check_app(app, version)

    os.makedirs(opts.out, exist_ok=True)
    out = dict(args)
    files = {}
    for role, suffix in ROLES:
        name = file_name(version, build, suffix)
        path = [p for r, _, p in parts if r == role][0]
        shutil.copyfile(path, os.path.join(opts.out, name))
        out[role] = dict(args[role], file=name)
        files[args[role]["offset"]] = name
        print("  %-8s %s  <- %s" % (args[role]["offset"], name, os.path.relpath(path, opts.build_dir)))
    out["flash_files"] = files
    dest = os.path.join(opts.out, flasher_args_name(version, build))
    write_json(dest, out)
    print("wrote", dest)
    write_factory(read_parts(out, opts.out, dest), os.path.join(opts.out, factory_name(version, build)))


def builds_in(folder, version):
    """The builds whose release files are in a folder, by their flasher arguments."""
    head, tail = "%s-%s-" % (PROJECT, version), "-flasher-args.json"
    found = sorted(n[len(head):-len(tail)] for n in os.listdir(folder) if n.startswith(head) and n.endswith(tail))
    found = [b for b in found if BUILD_RE.match(b)]
    if not found:
        raise Error("%s: no release files of %s" % (folder, version))
    for build in found:
        check_app(os.path.join(folder, app_name(version, build)), version)
    return found


def check_base(url):
    if not re.match(r"^https?://[^\s?#]+/$", url or ""):
        raise Error("--base-url: an http or https address ending in /, not %r" % url)


def cmd_release_json(opts):
    version = opts.version
    check_version(version)
    check_base(opts.base_url)
    with open(opts.notes, "r", encoding="utf-8") as f:
        notes = f.read()
    names = [app_name(version, b) for b in builds_in(opts.assets, version)]
    data = {
        "tag_name": version,
        "name": version,
        "body": notes,
        "assets": [{
            "name": name,
            "browser_download_url": opts.base_url + name,
            "size": os.path.getsize(os.path.join(opts.assets, name)),
        } for name in names],
    }
    os.makedirs(os.path.dirname(os.path.abspath(opts.out)), exist_ok=True)
    write_json(opts.out, data)
    if os.path.getsize(opts.out) >= 16 * 1024:
        raise Error("%s: bridges read 16 KB at most; shorten the notes" % opts.out)
    print("wrote %s: %s" % (opts.out, ", ".join(names)))


def write_sums(folder, version):
    """SHA256SUMS of a release's files, as sha256sum writes it. Returns their names."""
    names = sorted(n for n in os.listdir(folder) if n.startswith("%s-%s-" % (PROJECT, version)))
    with open(os.path.join(folder, SUMS), "w", encoding="ascii") as f:
        for name in names:
            with open(os.path.join(folder, name), "rb") as g:
                f.write("%s  %s\n" % (hashlib.sha256(g.read()).hexdigest(), name))
    return names


def read_sums(text, version):
    """{file name: SHA-256} of a release's SHA256SUMS."""
    sums = {}
    for line in text.splitlines():
        want, _, name = line.partition("  ")
        if not re.fullmatch(r"%s-%s-[a-z0-9.-]+" % (PROJECT, re.escape(version)), name):
            raise Error("%s: not a file of %s: %r" % (SUMS, version, name))
        sums[name] = want
    return sums


def check_sums(folder, version):
    """That a folder has a release's files, all of them and unchanged."""
    with open(os.path.join(folder, SUMS), "r", encoding="ascii") as f:
        sums = read_sums(f.read(), version)
    for name, want in sums.items():
        path = os.path.join(folder, name)
        if not os.path.isfile(path):
            raise Error("%s: missing" % path)
        with open(path, "rb") as f:
            if hashlib.sha256(f.read()).hexdigest() != want:
                raise Error("%s: not what %s says" % (path, SUMS))
    extra = {n for n in os.listdir(folder) if n.startswith(PROJECT + "-")} - set(sums)
    if extra or not sums:
        raise Error("%s: %s doesn't list %s" % (folder, SUMS, ", ".join(sorted(extra)) or "anything"))


def download(url):
    try:
        with urllib.request.urlopen(url, timeout=60) as r:
            return r.read()
    except urllib.error.HTTPError as e:
        raise Error("%s: %s" % (url, e))
    except (urllib.error.URLError, TimeoutError) as e:
        raise Error("%s: %s" % (url, e))


def cmd_fetch(opts):
    listing = download(opts.source)
    rel = json.loads(listing)
    version = rel.get("tag_name", "")
    check_version(version)
    base = {a.get("browser_download_url", "").rpartition("/")[0] for a in rel.get("assets", [])}
    if len(base) != 1:
        raise Error("%s: the images aren't in one place" % opts.source)
    base = base.pop() + "/"
    check_base(base)
    os.makedirs(opts.out, exist_ok=True)
    for name, want in read_sums(download(base + SUMS).decode("ascii"), version).items():
        data = download(base + name)
        if hashlib.sha256(data).hexdigest() != want:
            raise Error("%s: not what %s says" % (name, SUMS))
        with open(os.path.join(opts.out, name), "wb") as f:
            f.write(data)
        print("  fetched %s (%d bytes)" % (name, len(data)))
    with open(os.path.join(opts.out, "release.json"), "wb") as f:
        f.write(listing)
    builds_in(opts.out, version)


def lay_out(assets, out, base_url, lists=("release.json",), installer=True):
    """A release on the website. Returns its version."""
    check_base(base_url)
    rel = load_json(os.path.join(assets, "release.json"))
    version = rel.get("tag_name", "")
    check_version(version)
    builds = builds_in(assets, version)
    listed = {a.get("name"): a for a in rel.get("assets", [])}
    if sorted(listed) != sorted(app_name(version, b) for b in builds):
        raise Error("release.json: doesn't list the builds in %s" % assets)
    dest = os.path.join(out, version)
    os.makedirs(dest, exist_ok=True)
    for build in builds:
        name = app_name(version, build)
        src = os.path.join(assets, name)
        if os.path.getsize(src) != listed[name].get("size"):
            raise Error("%s: not the size release.json gives" % src)
        shutil.copyfile(src, os.path.join(dest, name))
        listed[name]["browser_download_url"] = "%s%s/%s" % (base_url, version, name)
        if installer:
            install_files(assets, out, version, build)
    # Last, and only what bridges read, so none hears of a file that isn't there.
    for name in lists:
        write_json(os.path.join(out, name), rel)
    print("wrote %s/ with %s%s" % (version, ", ".join(lists), ", and what the installer writes" if installer else ""))
    return version


def install_files(assets, out, version, build):
    args_path = os.path.join(assets, flasher_args_name(version, build))
    args = load_json(args_path)
    parts = read_parts(args, assets, args_path)
    if [p for r, _, p in parts if r == "app"] != [os.path.normpath(os.path.join(assets, app_name(version, build)))]:
        raise Error("%s: the app part is not %s" % (args_path, app_name(version, build)))
    factory = os.path.join(assets, factory_name(version, build))
    if not os.path.isfile(factory):
        raise Error("%s: missing" % factory)
    for path in [p for _, _, p in parts] + [factory]:
        shutil.copyfile(path, os.path.join(out, version, os.path.basename(path)))
    write_json(os.path.join(out, "manifest-%s.json" % build), {
        "name": FIRMWARE_NAME,
        "version": version,
        "new_install_prompt_erase": True,
        "new_install_improv_wait_time": IMPROV_WAIT_S,
        "builds": [{
            "chipFamily": CHIPS[args["extra_esptool_args"]["chip"]][1],
            "parts": [{"path": "%s/%s" % (version, os.path.basename(p)), "offset": off} for _, off, p in parts],
        }],
    })


def cmd_site(opts):
    lay_out(opts.assets, opts.out, opts.base_url, opts.list or ["release.json"], not opts.no_installer)


def cmd_sums(opts):
    builds_in(opts.assets, opts.version)
    print("\n".join(write_sums(opts.assets, opts.version)))


def cmd_newer(opts):
    sys.exit(0 if order(opts.a) > order(opts.b) else 1)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("assets", help="stage the release files from a build directory")
    a.add_argument("--version", required=True)
    a.add_argument("--build-dir", required=True)
    a.add_argument("--out", required=True)
    r = sub.add_parser("release-json", help="write the release.json attached to a release")
    r.add_argument("--version", required=True)
    r.add_argument("--assets", required=True)
    r.add_argument("--base-url", required=True)
    r.add_argument("--notes", required=True)
    r.add_argument("--out", required=True)
    u = sub.add_parser("sums", help="write the release's SHA256SUMS")
    u.add_argument("--version", required=True)
    u.add_argument("--assets", required=True)
    f = sub.add_parser("fetch", help="download the release that release.json names")
    f.add_argument("--source", required=True)
    f.add_argument("--out", required=True)
    s = sub.add_parser("site", help="lay out a release for the website")
    s.add_argument("--assets", required=True)
    s.add_argument("--base-url", required=True, help="where --out will be served")
    s.add_argument("--list", action="append", help="what bridges read there; may be given more than once")
    s.add_argument("--no-installer", action="store_true", help="the app images alone")
    s.add_argument("--out", required=True)
    n = sub.add_parser("newer", help="whether version A is newer than B")
    n.add_argument("a")
    n.add_argument("b")
    opts = ap.parse_args(argv)
    try:
        {"assets": cmd_assets, "release-json": cmd_release_json, "fetch": cmd_fetch, "site": cmd_site,
         "sums": cmd_sums, "newer": cmd_newer}[opts.cmd](opts)
    except Error as e:
        sys.exit("release.py: %s" % e)


if __name__ == "__main__":
    main()
