#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make the website: a first page and an install page for each language (standard library only).

    tools/build_site.py --out DIR [--serve [PORT]]

The text is in i18n/site.json, the style, the scripts, the mark and the
pictures in site/assets/. DIR/firmware/ holds the release that the install
page writes, laid out by `tools/release.py site`; without one the page says
there is nothing to install yet. DIR/demo/ is the bridge's own page with a
made-up home, from tools/build_demo.py. tools/pages.py does all of it for the
releases on GitHub. ESP Web Tools, which writes the board, is
fetched from the npm registry, compared with its pinned sha512 and served
from the site itself, so the pages ask nobody else for anything.

--serve shows it on this computer. Browsers allow a serial port on localhost
as they do on https, so the installer works there too.

    tools/build_site.py --font

fetches the title font again with the letters the titles use now, from
Google Fonts. Needed after a title got a new letter; the build says so.
"""

import argparse
import base64
import functools
import hashlib
import html
import http.server
import io
import json
import random
import re
import shutil
import sys
import tarfile
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import build_demo  # noqa: E402
import i18n  # noqa: E402

ASSETS = ROOT / "site" / "assets"
NAME = "ChiriBridge32"
BASE = "https://chiribridge32.ctsite.cc/"
REPO = "https://github.com/ctsite/ChiriBridge32"
BOBA, PAYPAL = "https://tasict.bobaboba.me", "https://paypal.me/tasict"

# To bump: npm view esp-web-tools@<version> dist.integrity, and read its
# dialog again: the steps on the page name its buttons.
EWT_VERSION = "10.5.2"
EWT_SHA512 = "i5qsHv1bnrb/9gmKEN7qIaDTMOMy6OctrgFVXStrU2s79erY2Z7IKydveNk0eDhQTarfwyR4eXspOUIF6kYawg=="
EWT_URL = "https://registry.npmjs.org/esp-web-tools/-/esp-web-tools-%s.tgz" % EWT_VERSION
EWT_DIR = "assets/esp-web-tools-%s" % EWT_VERSION

# The website's Google Analytics stream (assets/analytics.js), used after a
# visitor allows it. The ID is public: every page that asks has it. The
# bridges' reports go to a stream of their own, which only their relay knows
# (docs/usage-statistics.md). "" builds a site without analytics.
GA_ID = "G-4B4QBTPLRS"
GOOGLE = "https://www.google.com/policies/privacy/partners/"

# The title font, and the strings set in it.
FONT = "Chiron GoRound TC"
TITLES = ("h1", "map_h", "cam_h", "more_h", "demo_h", "home_h", "home_cols", "where_h", "fit_h", "need_h",
          "docs_h", "family_h", "support_h", "inst_h1", "before_h", "steps_h", "after_h", "usb_h", "esptool_h", "pv_h1",
          "pv_bridge_h", "pv_stats_h", "pv_site_h", "pv_end_h")


class Error(Exception):
    pass


def esc(s):
    return html.escape(str(s), quote=True)


MARKUP = re.compile(r"`([^`]+)`|\[([^\]]+)\]\(([^)\s]+)\)")


def rich(s, **values):
    """Text to HTML: `code` and [text](address), and {name} from the values."""
    for k, v in values.items():
        s = s.replace("{%s}" % k, str(v))
    out, at = [], 0
    for m in MARKUP.finditer(s):
        out.append(esc(s[at:m.start()]))
        out.append("<code>%s</code>" % esc(m.group(1)) if m.group(1) is not None
                   else '<a href="%s">%s</a>' % (esc(m.group(3)), esc(m.group(2))))
        at = m.end()
    return "".join(out) + esc(s[at:])


def title(s):
    """A title as HTML; what stands in corner brackets stays on one line."""
    return re.sub("(\u300c[^\u300d]{1,8}\u300d)", r'<span class="nb">\1</span>', esc(s))


def rows(pairs):
    return "".join("<div><dt>%s</dt><dd>%s</dd></div>" % (rich(a), rich(b)) for a, b in pairs)


# The pages: the folder of each, and what its title and description start with.
KINDS = {"home": "", "install": "install/", "privacy": "privacy/"}
KEYS = {"home": "", "install": "inst_", "privacy": "pv_"}

# ---------------------------------------------------------------- the floor plan

# x0, y0, x1, y1 of each room, in the order of the text's "rooms"; the room
# it is reached through, the two points on either side of that door, and
# whether the robot goes up and down in it.
PLAN = (
    {"box": (600, 0, 880, 660), "by": None, "door": [], "up": True},
    {"box": (880, 0, 1120, 220), "by": 0, "door": [(910, 130), (850, 130)], "up": False},
    {"box": (880, 220, 1120, 390), "by": 0, "door": [(910, 300), (850, 300)], "up": False},
    {"box": (880, 390, 1120, 660), "by": 0, "door": [(910, 470), (850, 470)], "up": True},
    {"box": (300, 420, 600, 660), "by": 0, "door": [(570, 520), (630, 520)], "up": True},
    {"box": (0, 420, 300, 660), "by": 4, "door": [(270, 560), (330, 560)], "up": False},
)
# Walls as lines, open where the doors are.
WALLS = ("M600 420V0H1120V660H0V420H600", "M880 0V98M880 162V268M880 332V438M880 502V660", "M880 220H1120M880 390H1120",
         "M600 420V488M600 552V660", "M300 420V528M300 592V660")
DOCK = (740, 632)
FAR = (4, 5)  # rooms a phone leaves out


def plan(t):
    # Specks and hairs, strewn the same way every time.
    r = random.Random(32)
    lint = "".join('<circle cx="%d" cy="%d" r="%.1f"/>' % (r.randrange(6, 154), r.randrange(6, 154), r.choice((.8, .8, 1.1, 1.5, 2.1))) for _ in range(46))
    lint += "".join('<path d="M%d %dq%d %d %d %d"/>' % (r.randrange(14, 140), r.randrange(14, 140), r.randrange(-9, 10), r.randrange(-9, 10), r.randrange(-13, 14), r.randrange(-13, 14))
                    for _ in range(7))
    room = lambda n: "M%d %dH%dV%dH%dZ" % (lambda b: (b[0], b[1], b[2], b[3], b[0]))(PLAN[n]["box"])  # noqa: E731
    far = lambda n: " far" if n in FAR else ""  # noqa: E731
    mid = lambda n: ((PLAN[n]["box"][0] + PLAN[n]["box"][2]) / 2, (PLAN[n]["box"][1] + PLAN[n]["box"][3]) / 2)  # noqa: E731
    data = {"rooms": [{"box": r["box"], "by": r["by"], "door": r["door"], "up": r["up"]} for r in PLAN],
            "dock": DOCK, "first": 1, "all": "-3 -3 1126 666", "near": "597 -3 526 666"}
    text = {"hint": t["plan_hint"], "on": t["plan_on"], "way": t["plan_way"], "back": t["plan_back"], "rooms": t["rooms"]}
    n = range(len(PLAN))
    return "".join([
        '<svg id="plan" class="plan" viewBox="-3 -3 1126 666" role="group" aria-label="%s" data-plan="%s">'
        % (esc(t["plan_label"]), esc(json.dumps(data, separators=(",", ":")))),
        '<defs><pattern id="lint" width="160" height="160" patternUnits="userSpaceOnUse" patternTransform="rotate(17)"><g class="lint">%s</g></pattern>' % lint,
        '<mask id="left" maskUnits="userSpaceOnUse" x="-3" y="-3" width="1126" height="666"><path d="M-3-3H1123V663H-3Z" fill="#fff"/>',
        '<g id="wipe" fill="none" stroke="#000" stroke-width="29" stroke-linecap="round" stroke-linejoin="round"/></mask></defs>',
        "".join('<path class="rm%s" style="fill:var(--r%d)" d="%s"/>' % (far(i), i, room(i)) for i in n),
        '<g id="tracks"></g>',
        '<g mask="url(#left)">%s</g>' % "".join('<g class="du%s"><path class="film" d="%s"/><path fill="url(#lint)" d="%s"/></g>' % (far(i), room(i), room(i)) for i in n),
        '<path class="dk" d="M%d 645h44v12h-44z"/>' % (DOCK[0] - 22),
        "".join('<path class="wl" d="%s"/>' % d for d in WALLS),
        "".join('<text class="nm%s" x="%d" y="%d" aria-hidden="true">%s</text>' % (far(i), mid(i)[0], mid(i)[1] + 7, esc(name[:1].upper() + name[1:]))
                for i, name in enumerate(t["rooms"])),
        '<g id="bot" transform="translate(%d %d) rotate(-90)"><circle class="bt" r="16"/><circle class="bl" cx="-2" r="5"/><path class="bl" d="M9-6a11 11 0 0 1 0 12"/></g>' % DOCK,
        "".join('<g class="hit%s" role="button" tabindex="0" data-room="%d" aria-label="%s"><path d="%s"/><g class="no" transform="translate(%d %d)" aria-hidden="true"><circle r="15"/><text y="6"></text></g></g>'
                % (far(i), i, esc(t["plan_go"].replace("{room}", t["rooms"][i])), room(i), PLAN[i]["box"][0] + 28, PLAN[i]["box"][1] + 28) for i in n),
        '</svg><p id="tell" class="tell" role="status" data-text="%s"></p>' % esc(json.dumps(text, ensure_ascii=False)),
    ])


# What a robot sees: a home from 10 cm above the floor.
EYE = ('<svg viewBox="0 0 560 420" preserveAspectRatio="xMidYMid slice" aria-hidden="true"><path fill="#6B5FA3" d="M0 0h560v420H0z"/>'
       '<path fill="#8478BA" d="M0 214h560v206H0z"/><path fill="#584C8C" d="M0 206h560v9H0z"/>'
       '<path stroke="#9A8FCB" stroke-width="2" d="M280 214 120 420M280 214 440 420M280 214-80 420M280 214 640 420M280 214v206" opacity=".55"/>'
       '<path fill="#4A3F7A" d="M308 96h252v104H308z"/><path fill="#352C5C" d="M316 200h244v22H316z"/><path fill="#2A2247" d="M330 222h12v14h-12zM520 222h12v14h-12z"/>'
       '<path fill="#40366C" d="M-10-10h214v44H-10z"/><path fill="#2A2247" d="M26 34h22l-5 262H31zM150 34h18l-4 214h-10z"/>'
       '<path fill="#C9A24B" d="M430 0h20l5 62h-30z"/><path fill="#F4E3B2" d="M404 62h72l14 48H390z"/>'
       '<g fill="#B7ADDF"><ellipse cx="372" cy="238" rx="13" ry="7"/><ellipse cx="386" cy="233" rx="9" ry="6"/><ellipse cx="236" cy="330" rx="20" ry="10"/><ellipse cx="256" cy="324" rx="12" ry="8"/></g>'
       '<g fill="none" stroke="#fff" stroke-width="3" stroke-linecap="round" opacity=".85"><path d="M24 62V24h38M498 24h38v38M536 358v38h-38M62 396H24v-38"/></g></svg>')


# GitHub's mark.
GITHUB = ('<svg viewBox="0 0 24 24" width="26" height="26" aria-hidden="true" fill="currentColor">'
          '<path d="M10.226 17.284c-2.965-.36-5.054-2.493-5.054-5.256 0-1.123.404-2.336 1.078-3.144-.292-.741-.247'
           '-2.314.09-2.965.898-.112 2.111.36 2.83 1.01.853-.269 1.752-.404 2.853-.404 1.1 0 1.999.135 2.807.382.696'
           '-.629 1.932-1.1 2.83-.988.315.606.36 2.179.067 2.942.72.854 1.101 2 1.101 3.167 0 2.763-2.089 4.852-5.098 '
           '5.234.763.494 1.28 1.572 1.28 2.807v2.336c0 .674.561 1.056 1.235.786 4.066-1.55 7.255-5.615 7.255-10.646'
           'C23.5 6.188 18.334 1 11.978 1 5.62 1 .5 6.188.5 12.545c0 4.986 3.167 9.12 7.435 10.669.606.225 1.19-.18 '
           '1.19-.786V20.63a2.9 2.9 0 0 1-1.078.224c-1.483 0-2.359-.808-2.987-2.313-.247-.607-.517-.966-1.034-1.033'
           '-.27-.023-.359-.135-.359-.27 0-.27.45-.471.898-.471.652 0 1.213.404 1.797 1.235.45.651.921.943 1.483.943'
           '.561 0 .92-.202 1.437-.719.382-.381.674-.718.944-.943"/></svg>')
# The author's other projects, in the order of the text's "family"; each has
# its mark in site/assets/family/.
FAMILY = ("kazebridge32", "namibridge32", "zigrouter")


# ---------------------------------------------------------------- pages

def in_repo(s):
    """Addresses of the repository's documents, as the text names them."""
    return s.replace("](docs/", "](%s/blob/main/docs/" % REPO)


def family(t, up, assets):
    """The author's other projects: rooms next door, with doors between them."""
    rooms = "".join('<li><h3><img src="%s" width="40" height="40" alt="" loading="lazy">%s</h3><p class="for">%s</p><p>%s</p><p class="to"><a href="%s">%s</a></p></li>'
                    % (up + assets[slug + ".svg"], esc(name), esc(hook), rich(what), esc(url), esc(go)) for slug, (name, hook, what, url, go) in zip(FAMILY, t["family"]))
    return '<section id="family"><h2>%s</h2><p>%s</p><ul class="next">%s</ul></section>' % (title(t["family_h"]), rich(t["family_p"]), rooms)


def support(t, up, assets):
    return ('<section class="give" id="support"><div><h2>%s</h2><p>%s</p></div><div><p class="act"><a class="go" href="%s"><img src="%s" width="24" height="24" alt="">%s</a>'
            '<a class="quiet" href="%s">%s</a></p><p class="sub">%s</p></div></section>'
            % (title(t["support_h"]), rich(t["support_p"]), BOBA, up + assets["boba.png"], esc(t["support_boba"]), PAYPAL, esc(t["support_paypal"]), rich(t["support_note"])))


def shot(up, reg_code, name, alt, assets):
    """A picture of the bridge's page, light and dark."""
    light, dark = ("%s-%s-%s.webp" % (name, reg_code, x) for x in ("light", "dark"))
    if light not in assets:
        return ""
    return ('<figure class="shot"><picture><source srcset="%s" media="(prefers-color-scheme: dark)"><img src="%s" alt="%s" width="780" height="1520" loading="lazy"></picture></figure>'
            % (up + assets[dark], up + assets[light], esc(alt)))


def demo(t, up, code, base):
    """The bridge's page to try, in a frame like the pictures. On a small
    screen there is only the link: a phone inside a phone holds the scrolling.
    The frame begins with the robot that is at work, the link with both. It is
    filled when somebody comes near (site.js)."""
    at = "%sdemo/?l=%s" % (up, code)
    robot = "#r/" + build_demo.mock.DEVICES[build_demo.AT_WORK][0]
    with open(ROOT / "tools" / "mock_names.json", encoding="utf-8") as f:
        names = json.load(f)
    robots = names.get(code, names["en"])["robots"]   # a new language may not have names yet
    say = {"r1": robots[0], "r2": robots[1], "plat": i18n.load_ui(i18n.load_registry(base), base)[code]["platT"]}
    tips = "".join("<div><dt>%s</dt><dd>%s</dd></div>" % (rich(a), rich(b, **say)) for a, b in t["demo_l"])
    return ('<section class="pair try" id="demo"><div><h2>%s</h2><p>%s</p><dl class="ways">%s</dl><p class="sub">%s</p>'
            '<p class="act"><a class="go" href="%s">%s</a><button type="button" class="quiet" data-reset hidden>%s</button></p></div>'
            '<div class="shot"><iframe data-src="%s" title="%s"></iframe></div></section>'
            % (title(t["demo_h"]), rich(t["demo_p"]), tips, rich(t["demo_note"]), at, esc(t["demo_open"]), esc(t["demo_reset"]), at + robot, esc(t["demo_frame"])))


def home(t, up, code, assets, base):
    table = ('<div class="scroll" tabindex="0"><table><thead><tr><td></td>%s</tr></thead><tbody>%s</tbody></table></div>'
             % ("".join('<th scope="col">%s</th>' % esc(c) for c in t["home_cols"]),
                "".join('<tr><th scope="row">%s</th>%s</tr>' % (esc(r[0]), "".join('<td data-col="%s">%s</td>' % (esc(c), esc(v)) for c, v in zip(t["home_cols"], r[1:])))
                        for r in t["home_rows"])))
    go = '<a class="go" href="install/">%s</a>' % esc(t["cta"])
    return [
        '<div class="home"><div class="say"><h1>%s</h1><p>%s</p><p class="act">%s<a class="quiet" href="#demo">%s</a></p><p class="sub">%s</p></div>%s</div>' % (title(t["h1"]), rich(t["lede"]), go, esc(t["cta_demo"]), rich(t["cta_note"]), plan(t)),
        '<section class="side"><h2>%s</h2><div>%s</div></section>' % (title(t["fit_h"]), "".join("<p>%s</p>" % rich(t[k]) for k in ("fit_p", "fit_no", "fit_beta"))),
        '<section class="pair"><div><h2>%s</h2><p>%s</p><dl class="ways">%s</dl></div>%s</section>' % (title(t["map_h"]), rich(t["map_p"]), rows(t["map_l"]), shot(up, code, "map", t["map_alt"], assets)),
        '<section class="eye"><div><h2>%s</h2><p>%s</p></div>%s</section>' % (title(t["cam_h"]), rich(t["cam_p"]), EYE),
        '<section class="pair flip"><div><h2>%s</h2><p>%s</p><dl class="ways">%s</dl></div>%s</section>' % (title(t["more_h"]), rich(t["more_p"]), rows(t["more_l"]), shot(up, code, "more", t["more_alt"], assets)),
        demo(t, up, code, base),
        '<section><h2>%s</h2><p>%s</p>%s<p>%s</p></section>' % (title(t["home_h"]), rich(t["home_p"]), table, rich(t["home_mqtt"])),
        '<section class="side"><h2>%s</h2><dl class="rows">%s</dl></section>' % (title(t["where_h"]), rows(t["where_l"])),
        '<section class="side"><h2>%s</h2><div><dl class="rows">%s</dl><p class="end">%s</p></div></section>' % (title(t["need_h"]), rows(t["need_l"]), go),
        '<section class="side"><h2>%s</h2><div><p class="sub">%s</p><dl class="rows docs">%s</dl></div></section>' % (title(t["docs_h"]), rich(t["docs_p"]), rows((in_repo(a), b) for a, b in t["docs"])),
        family(t, up, assets),
    ]


def esptool(up, release, parts):
    name = lambda path: path.rsplit("/", 1)[-1]  # noqa: E731
    files = "".join('<li><a href="%sfirmware/%s" download>%s</a></li>' % (up, esc(p), esc(name(p))) for p, _ in parts)
    cmd = " \\\n  ".join(["esptool --chip %s write-flash" % release["chip"]] +
                         ["0x%x %s" % (off, name(p)) for p, off in parts])
    return '<ul class="files">%s</ul>\n<pre tabindex="0"><code>%s</code></pre>' % (files, esc(cmd))


def install(t, up, release):
    # The lanes a robot leaves behind.
    swept = '<svg class="swept" viewBox="0 0 520 300" aria-hidden="true"><path d="M20 20H480a13 13 0 0 1 0 26H20a13 13 0 0 0 0 26H480a13 13 0 0 1 0 26H20" transform="scale(1 2.6)" vector-effect="non-scaling-stroke"/></svg>'
    if release:
        box = "".join([
            '<div id="install"><esp-web-install-button manifest="%sfirmware/%s">' % (up, esc(release["manifest"])),
            '<button slot="activate" type="button" class="go">%s</button>' % esc(t["connect"]),
            '<p slot="unsupported" class="warn">%s</p>' % rich(t["unsupported"]),
            '<p slot="not-allowed" class="warn">%s</p>' % rich(t["not_allowed"]),
            '</esp-web-install-button><p class="warn missing" role="alert">%s</p><noscript><p class="warn">%s</p></noscript></div>' % (rich(t["ewt_missing"]), rich(t["noscript"])),
            '<p class="ver">%s <a href="%s/releases/tag/%s">%s</a></p>' % (rich(t["inst_version"], version=release["version"]), REPO, esc(release["version"]), esc(t["inst_notes"])),
            '<p class="ver">%s</p>' % rich(t["inst_beta"]) if "-" in release["version"] else ""])
    else:
        box = '<p class="warn">%s</p>' % rich(t["inst_none"])
    out = ['<section class="inst">%s<h1>%s</h1><p>%s</p>%s</section>' % (swept, title(t["inst_h1"]), rich(t["inst_lede"]), box),
           '<section class="side"><h2>%s</h2><dl class="rows">%s</dl></section>' % (title(t["before_h"]), rows(t["before_l"])),
           '<section class="side"><h2>%s</h2><div><p class="sub">%s</p><ol class="steps">%s</ol></div></section>'
           % (title(t["steps_h"]), rich(t["steps_p"]), "".join("<li><div><h3>%s</h3><p>%s</p></div></li>" % (rich(a), rich(b)) for a, b in t["steps"])),
           '<section class="side"><h2>%s</h2><dl class="rows">%s</dl></section>' % (title(t["after_h"]), rows(t["after_l"])),
           '<section class="side"><h2>%s</h2><dl class="rows">%s</dl></section>' % (title(t["usb_h"]), rows(t["usb_l"]))]
    if release:
        out.append('<section class="side"><h2 id="esptool">%s</h2><div><p>%s</p><h3>%s</h3>%s<h3>%s</h3>%s</div></section>'
                   % (title(t["esptool_h"]), rich(t["esptool_p"]), rich(t["esptool_factory"]), esptool(up, release, [(release["factory"], 0)]),
                      rich(t["esptool_parts"]), esptool(up, release, release["parts"])))
    # Whoever has just written a board may have others at hand.
    out.append('<p class="line">%s</p>' % rich(t["family_line"], **{slug: x[3] for slug, x in zip(FAMILY, t["family"])}))
    return out


def consent_button(t, hidden=" hidden"):
    return '<button type="button" class="quiet" data-consent-reset%s>%s</button>' % (hidden, esc(t["foot_analytics"]))


def consent_bar(t, privacy):
    """The question itself, in a template: analytics.js puts it on the page,
    so crawlers and link previews that run no scripts never see it, and
    data-nosnippet keeps it out of the search results of those that do."""
    return ('<template id="consent-bar"><section class="consent" aria-label="%s" data-nosnippet><p>%s <a href="%s#website">%s</a></p>'
            '<div><button type="button" data-consent="denied">%s</button><button type="button" data-consent="granted">%s</button></div></section></template>'
            % (esc(t["ga_label"]), esc(t["ga_text"]), privacy, esc(t["foot_privacy"]), esc(t["ga_decline"]), esc(t["ga_allow"])))


def privacy(t, ga):
    """What the bridge and this site send. The bridge's page links to
    #statistics, the question about analytics to #website."""
    links = {"issues": REPO + "/issues", "google": GOOGLE}

    def told(pairs):
        # The button isn't copy: a mark holds its place through the markup.
        return '<dl class="rows">%s</dl>' % "".join("<div><dt>%s</dt><dd>%s</dd></div>" % (
            esc(a), rich(b, choice="\0", **links).replace("\0", consent_button(t, ""))) for a, b in pairs)
    points = lambda items: '<ul class="says">%s</ul>' % "".join("<li>%s</li>" % rich(x) for x in items)  # noqa: E731
    part = lambda name, head, *inner: '<section class="side" id="%s"><h2>%s</h2><div>%s</div></section>' % (name, title(head), "".join(inner))  # noqa: E731
    return ['<section class="lead"><h1>%s</h1><p class="sub">%s</p><p>%s</p></section>' % (title(t["pv_h1"]), esc(t["pv_date"]), rich(t["pv_lead"])),
            part("bridge", t["pv_bridge_h"], told(t["pv_bridge"])),
            part("statistics", t["pv_stats_h"], "".join("<p>%s</p>" % rich(x) for x in t["pv_stats"]), points(t["pv_stats_list"]), told(t["pv_stats_more"])),
            part("website", t["pv_site_h"], "<p>%s</p>" % rich(t["pv_site"]),
                 points(t["pv_site_list"] + ([t["pv_site_kept"]] if ga else [])),
                 told((t["pv_site_ga"] if ga else []) + t["pv_site_more"])),
            part("questions", t["pv_end_h"], "<p>%s</p>" % rich(t["pv_end"], **links))]


def page(reg, text, code, kind, release, assets, base, ga):
    t, lang = text[code], reg["by_code"][code]
    sub = KINDS[kind]
    here = lang["site"]["dir"] + sub
    up = "../" * here.count("/")
    a = lambda name: up + assets[name]  # noqa: E731
    title, desc = [t[KEYS[kind] + k] for k in ("title", "desc")]
    others = [c for c in i18n.codes(reg) if c != code]
    where = lambda c: (up + reg["by_code"][c]["site"]["dir"] + sub) or "./"  # noqa: E731
    head = ['<!doctype html>', '<html lang="%s">' % esc(lang["html"]), '<head>', '<meta charset="utf-8">',
            '<meta name="viewport" content="width=device-width, initial-scale=1">',
            '<title>%s</title>' % esc(title), '<meta name="description" content="%s">' % esc(desc),
            '<link rel="canonical" href="%s">' % (BASE + here),
            '<meta property="og:site_name" content="%s">' % NAME, '<meta property="og:type" content="website">',
            '<meta property="og:title" content="%s">' % esc(title), '<meta property="og:description" content="%s">' % esc(desc),
            '<meta property="og:url" content="%s">' % (BASE + here), '<meta property="og:locale" content="%s">' % esc(lang["site"]["og_locale"]),
            '<meta property="og:image" content="%s">' % (BASE + assets.get("og-%s.png" % code, assets["og-%s.png" % reg["default"]])),
            '<meta property="og:image:width" content="1200">', '<meta property="og:image:height" content="630">',
            '<meta property="og:image:alt" content="%s">' % esc(t["og_alt"]), '<meta name="twitter:card" content="summary_large_image">',
            '<meta name="theme-color" content="#F4F3F7" media="(prefers-color-scheme: light)">',
            '<meta name="theme-color" content="#1B1824" media="(prefers-color-scheme: dark)">',
            '<link rel="icon" href="%s" type="image/svg+xml">' % a("icon.svg"),
            '<link rel="preload" href="%s" as="font" type="font/woff2" crossorigin>' % a("title.woff2"),
            '<link rel="stylesheet" href="%s">' % a("site.css"),
            '<style>body { font-family: %s; } h1, h2, thead th { font-family: "Chiri Title", %s; }</style>' % (lang["font"], lang["font"])]
    head += ['<link rel="alternate" hreflang="%s" href="%s">' % (esc(h), BASE + reg["by_code"][c]["site"]["dir"] + sub)
             for c, h in [(c, reg["by_code"][c]["site"]["hreflang"]) for c in i18n.codes(reg)] + [(reg["default"], "x-default")]]
    if code == reg["default"]:
        # A first visit goes to the browser's language; one picked on the page stays.
        head.append("<script>try{if(!localStorage.getItem('lang')){var t=(navigator.language||'').toLowerCase(),d=%s,c=%s;"
                    "%s.some(function(r){if(t.indexOf(r[0])===0){c=r[1];return true}});"
                    "if(d[c])location.replace(%s+d[c]+%s+location.hash)}}catch(e){}</script>"
                    % (json.dumps({c: reg["by_code"][c]["site"]["dir"] for c in i18n.codes(reg)}), json.dumps(reg["default"]),
                       json.dumps(i18n.detect_table(reg)), json.dumps(up or "./"), json.dumps(sub)))
    head.append('<script src="%s" defer></script>' % a("site.js"))
    if ga:
        head.append('<script src="%s" data-id="%s" data-host="%s" data-lang="%s" data-page="%s" defer></script>'
                    % (a("analytics.js"), esc(ga), BASE.split("/")[2], esc(lang["html"]), kind))
    if kind == "home":
        head.append('<script src="%s" defer></script>' % a("plan.js"))
    elif kind == "install" and release:
        head.append('<script type="module" src="%s%s/install-button.js"></script>' % (up, EWT_DIR))
    head.append('</head>')
    links = "".join('<a href="%s" lang="%s" hreflang="%s" data-lang="%s" aria-label="%s"><span class="wide">%s</span><span class="slim">%s</span></a>'
                    % (where(c), esc(reg["by_code"][c]["html"]), esc(reg["by_code"][c]["site"]["hreflang"]), esc(c), *[esc(reg["by_code"][c][k]) for k in ("name", "name", "label")]) for c in others)
    nav = '<a class="in"%s>%s</a>' % (' href="./" aria-current="page"' if kind == "install" else ' href="%sinstall/"' % ("../" if sub else ""), esc(t["nav_install"]))
    nav += '<a class="wide" href="%s/tree/main/docs">%s</a>' % (REPO, esc(t["nav_docs"]))
    nav += '<a class="tip" href="%s" aria-label="%s"><img src="%s" width="24" height="24" alt=""><span>%s</span></a>' % (BOBA, esc(t["support_boba"]), a("boba.png"), esc(t["support_boba"]))
    repo = ('<a class="repo" href="%s" aria-label="%s">%s<span>%s%s</span></a>'
            % (REPO, esc(t["nav_repo"].replace("{repo}", NAME)), GITHUB, NAME, "<small>%s</small>" % esc(release["version"]) if release else ""))
    links_out = zip(t["foot_links"], (REPO, REPO + "/releases", REPO + "/issues", REPO + "/blob/main/LICENSE"))
    away = "./" if kind == "privacy" else "../privacy/" if sub else "privacy/"
    foot = [rich(t["foot_made"]), "".join('<a href="%s">%s</a>' % (url, esc(name)) for name, url in links_out)
            + '<a href="%s"%s>%s</a>' % (away, ' aria-current="page"' if kind == "privacy" else "", esc(t["foot_privacy"])) + (consent_button(t) if ga else "")]
    foot += [rich(p) for p in t["foot"]] + ([rich(t["inst_foot"], ewt=EWT_VERSION, license=up + EWT_DIR + "/LICENSE")] if kind == "install" and release else [])
    body = ['<body%s>' % (' class="doc"' if sub else ""), '<a class="skip" href="#main">%s</a>' % esc(t["skip"]),
            consent_bar(t, away) if ga else "",
            '<header class="wrap top"><a class="mark" href="%s"><img src="%s" alt="" width="34" height="34">%s</a>%s%s%s</header>'
            % ("../" if sub else "./", a("icon.svg"), NAME, nav, links, repo),
            '<main id="main" class="wrap">'] + (
                privacy(t, ga) if kind == "privacy" else install(t, up, release) if sub else home(t, up, code, assets, base)) + [
            support(t, up, assets) if kind != "privacy" else "",
            '</main>', '<footer class="wrap">%s</footer>' % "".join("<p>%s</p>" % p for p in foot), '</body>', '</html>', '']
    return "\n".join(head + body)


# ---------------------------------------------------------------- files

def load_release(firmware):
    """What `tools/release.py site` laid out: version, manifest, parts and factory image."""
    if not firmware.is_dir():
        return None
    found = sorted(firmware.glob("manifest-*.json"))
    if len(found) != 1:
        raise Error("%s: %d manifests; the page installs one board's firmware" % (firmware, len(found)))
    m = json.loads(found[0].read_text(encoding="utf-8"))
    parts = [(p["path"], p["offset"]) for p in m["builds"][0]["parts"]]
    factory = parts[-1][0][:-len(".bin")] + "-factory.bin"
    for path in [p for p, _ in parts] + [factory]:
        if not (firmware / path).is_file():
            raise Error("%s: %s is missing" % (firmware, path))
    return {"version": m["version"], "manifest": found[0].name, "parts": parts, "factory": factory,
            "chip": m["builds"][0]["chipFamily"].lower().replace("-", "")}


def fetch(url, agent="build_site"):
    try:
        with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": agent}), timeout=60) as r:
            return r.read()
    except (urllib.error.URLError, TimeoutError) as e:
        raise Error("%s: %s" % (url.split("?")[0], e))


def unpack_esp_web_tools(dest):
    """The pinned release's web bundle and licence."""
    data = fetch(EWT_URL)
    if base64.b64encode(hashlib.sha512(data).digest()).decode() != EWT_SHA512:
        raise Error("%s isn't the pinned file" % EWT_URL)
    dest.mkdir(parents=True)
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tar:
        for m in tar.getmembers():
            name = m.name.removeprefix("package/dist/web/") if m.name != "package/LICENSE" else "LICENSE"
            if m.isfile() and "/" not in name:
                (dest / name).write_bytes(tar.extractfile(m).read())
    for name in ("install-button.js", "LICENSE"):
        if not (dest / name).is_file():
            raise Error("ESP Web Tools %s has no %s" % (EWT_VERSION, name))


def letters(text):
    """Every letter the titles use, once, in order."""
    said = "".join("".join(t[k]) for t in text.values() for k in TITLES)
    return "".join(sorted(set(said) - {" "}))


def fetch_font(text):
    want = letters(text)
    css = fetch("https://fonts.googleapis.com/css2?" + urllib.parse.urlencode({"family": FONT + ":wght@800", "text": want}),
                "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0 Safari/537.36").decode()
    found = re.findall(r"url\((https://fonts\.gstatic\.com/[^)]+)\) format\('woff2'\)", css)
    if len(found) != 1:
        raise Error("Google Fonts gave %d files for the title font" % len(found))
    data = fetch(found[0])
    if data[:4] != b"wOF2":
        raise Error("Google Fonts gave no woff2 file")
    (ASSETS / "font" / "title.woff2").write_bytes(data)
    (ASSETS / "font" / "letters.txt").write_text(want + "\n", encoding="utf-8")
    print("build_site: title font with %d letters, %d bytes" % (len(want), len(data)))


def build(out, base, ga=GA_ID):
    reg = i18n.load_registry(base)
    text = i18n.load_site(reg, base)
    release = load_release(out / "firmware")
    have = (ASSETS / "font" / "letters.txt").read_text(encoding="utf-8")
    lost = "".join(c for c in letters({c: text[c] for c in text if (i18n.I18N_DIR / "ui" / (c + ".json")).is_file()}) if c not in have)
    if lost:
        raise Error("the title font lacks %s: run tools/build_site.py --font" % lost)
    shutil.rmtree(out / "assets", ignore_errors=True)
    (out / "assets").mkdir(parents=True)
    if release:
        unpack_esp_web_tools(out / EWT_DIR)
    else:
        print("build_site: no release in %s, so nothing to install" % (out / "firmware"), file=sys.stderr)
    # By their content, so a browser never keeps an old one with a new page.
    assets = {}
    for path in sorted(p for p in ASSETS.rglob("*") if p.suffix in (".css", ".js", ".svg", ".webp", ".png", ".woff2")):
        data = path.read_bytes()
        if path.name == "site.css":
            data = data.replace(b"font/title.woff2", b"%s" % assets["title.woff2"].split("/")[-1].encode())
        assets[path.name] = "assets/%s-%s%s" % (path.stem, hashlib.sha256(data).hexdigest()[:10], path.suffix)
        (out / assets[path.name]).write_bytes(data)
    shutil.copyfile(ASSETS / "font" / "OFL.txt", out / "assets" / "OFL.txt")
    for code in text:
        for kind in KINDS:
            dest = out / reg["by_code"][code]["site"]["dir"] / KINDS[kind] / "index.html"
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_text(page(reg, text, code, kind, release, assets, base, ga), encoding="utf-8")
    pages = [reg["by_code"][c]["site"]["dir"] + sub for sub in KINDS.values() for c in text]
    (out / "sitemap.xml").write_text('<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n%s</urlset>\n'
                                     % "".join("<url><loc>%s</loc></url>\n" % (BASE + x) for x in pages), encoding="utf-8")
    (out / "robots.txt").write_text("User-agent: *\nAllow: /\nSitemap: %ssitemap.xml\n" % BASE, encoding="utf-8")
    build_demo.build(out, assets["demo.js"], release and release["version"])
    print("build_site: %s, %s" % (out, "installs " + release["version"] if release else "nothing to install"))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--out", type=Path, help="the folder to write, with firmware/ in it")
    p.add_argument("--i18n", type=Path, default=i18n.I18N_DIR, help="another copy of i18n/")
    p.add_argument("--ga", default=GA_ID, metavar="ID", help="another Google Analytics stream, for a test")
    p.add_argument("--serve", type=int, nargs="?", const=8034, metavar="PORT", help="show it on this computer")
    p.add_argument("--font", action="store_true", help="fetch the title font again")
    a = p.parse_args()
    if a.font:
        fetch_font(i18n.load_site(i18n.load_registry(a.i18n), a.i18n))
        return
    if not a.out:
        p.error("--out is needed")
    build(a.out, a.i18n, a.ga)
    if a.serve:
        print("build_site: http://localhost:%d/" % a.serve)
        http.server.ThreadingHTTPServer(("127.0.0.1", a.serve), functools.partial(
            http.server.SimpleHTTPRequestHandler, directory=a.out)).serve_forever()


if __name__ == "__main__":
    try:
        main()
    except (Error, i18n.I18nError) as e:
        sys.exit("build_site: %s" % e)
