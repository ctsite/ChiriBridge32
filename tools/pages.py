#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Lay out the website with what GitHub has released (standard library, and gh).

    tools/pages.py --repo OWNER/NAME --out DIR

.github/workflows/pages.yml runs it and puts DIR on GitHub Pages. It asks gh,
GitHub's command line tool, for the latest release and the newest beta, and
fetches their files, compared with SHA256SUMS. In DIR are then

    firmware/       the images that bridges fetch, with release.json for the
                    Stable channel and beta.json for the Beta channel, and
                    what the installer writes
    and the pages of tools/build_site.py.

beta.json is the newest beta while that is newer than the latest release, and
the latest release otherwise, so a bridge on a beta finds the release that
follows it (docs/firmware-update.md, Channels). The installer writes the
latest release; only before the first one is it the newest beta.
"""

import argparse
import json
import subprocess
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import build_site  # noqa: E402
import i18n  # noqa: E402
import release  # noqa: E402


class Failed(Exception):
    pass


def gh(*args):
    r = subprocess.run(["gh", *args], capture_output=True, text=True)
    if r.returncode:
        raise Failed("gh %s: %s" % (" ".join(args), r.stderr.strip() or r.returncode))
    return r.stdout


def newest(repo):
    """The versions for Stable and Beta, None for what there is none of."""
    stable, beta = [], []
    for x in json.loads(gh("api", "repos/%s/releases?per_page=100" % repo)):
        if not x["draft"]:
            (beta if x["prerelease"] else stable).append(x["tag_name"])
    stable, beta = (max(x, key=release.order, default=None) for x in (stable, beta))
    if stable and beta and release.order(beta) < release.order(stable):
        beta = None
    return stable, beta


def fetched(repo, version, folder):
    folder.mkdir()
    gh("release", "download", version, "--repo", repo, "--dir", str(folder), "--pattern", "%s-%s-*" % (release.PROJECT, version),
       "--pattern", "release.json", "--pattern", release.SUMS)
    release.check_sums(folder, version)
    return folder


def lay_out(repo, out):
    if out.exists() and any(out.iterdir()):
        raise Failed("%s isn't empty" % out)
    stable, beta = newest(repo)
    print("Stable: %s. Beta: %s." % (stable or "none yet", beta or stable or "none yet"))
    firmware, base = out / "firmware", build_site.BASE + "firmware/"
    with tempfile.TemporaryDirectory() as d:
        if stable:
            release.lay_out(fetched(repo, stable, Path(d, "stable")), firmware, base,
                            ["release.json"] if beta else ["release.json", "beta.json"])
        if beta:
            release.lay_out(fetched(repo, beta, Path(d, "beta")), firmware, base, ["beta.json"], installer=not stable)
    build_site.build(out, i18n.I18N_DIR)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--repo", required=True)
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    lay_out(a.repo, a.out)


if __name__ == "__main__":
    try:
        main()
    except (Failed, release.Error, build_site.Error, i18n.I18nError) as e:
        sys.exit("pages: %s" % e)
