#!/usr/bin/env python3
"""Build a Control4 .c4z from a driver directory without external tools.

Resolves every require("x.y") reachable from drivers/<name>/driver.lua against
src/ and vendor/ (the same search path as the tests and as control4-mqtt's
squish build), wraps each module in package.preload, puts the driver's own
code last, stamps the version into driver.xml, renders the documentation and
zips it all as dist/<name>.c4z.

Usage: tools/bundle.py <driver-name> [version]
"""
import datetime
import html
import os
import re
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SEARCH = [os.path.join(ROOT, "src"), os.path.join(ROOT, "vendor")]
REQUIRE = re.compile(r"""require\s*\(?\s*["']([\w\.\-]+)["']""")


def find(module):
    rel = module.replace(".", os.sep)
    for base in SEARCH:
        for cand in (rel + ".lua", os.path.join(rel, "init.lua")):
            path = os.path.join(base, cand)
            if os.path.isfile(path):
                return path
    return None


def closure(entry_text):
    order, seen, missing = [], set(), set()

    def visit(text):
        for mod in REQUIRE.findall(text):
            if mod in seen:
                continue
            path = find(mod)
            if path is None:
                missing.add(mod)
                continue
            seen.add(mod)
            src = open(path, encoding="utf-8").read()
            visit(src)
            order.append((mod, src))

    visit(entry_text)
    return order, missing


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    name = sys.argv[1]
    version = sys.argv[2] if len(sys.argv) > 2 else datetime.date.today().strftime("%Y%m%d") + "00"
    ddir = os.path.join(ROOT, "drivers", name)
    entry = open(os.path.join(ddir, "driver.lua"), encoding="utf-8").read()
    modules, missing = closure(entry)
    if missing:
        print("not bundled (must be provided by the controller):", ", ".join(sorted(missing)))
    parts = ["-- " + name + " " + version + " (bundled by tools/bundle.py)\n"]
    for mod, src in modules:
        parts.append('package.preload["%s"] = function(...)\n%s\nend\n' % (mod, src))
    parts.append(entry)
    lua = "\n".join(parts)

    xml = open(os.path.join(ddir, "driver.xml"), encoding="utf-8").read()
    xml = re.sub(r"<version\s*/>|<version>.*?</version>", "<version>%s</version>" % version, xml, count=1)
    stamp = datetime.datetime.now().strftime("%m/%d/%Y %I:%M %p")
    xml = re.sub(r"<modified\s*/>|<modified>.*?</modified>", "<modified>%s</modified>" % stamp, xml, count=1)

    dist = os.path.join(ROOT, "dist")
    os.makedirs(dist, exist_ok=True)
    out = os.path.join(dist, name + ".c4z")
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("driver.lua", lua)
        z.writestr("driver.xml", xml)
        www = os.path.join(ddir, "www")
        for base, _, files in os.walk(www):
            for f in files:
                path = os.path.join(base, f)
                z.write(path, os.path.relpath(path, ddir))
        doc = os.path.join(www, "documentation", "index.md")
        if os.path.isfile(doc):
            z.writestr("www/documentation/index.html", render(open(doc, encoding="utf-8").read()))
    print("built", out, "version", version, "modules", len(modules))


def render(md):
    try:
        import markdown  # optional, nicer output
        body = markdown.markdown(md, extensions=["tables"])
    except ImportError:
        body = "<pre>" + html.escape(md) + "</pre>"
    return "<!DOCTYPE html><html><head><meta charset='utf-8'></head><body>" + body + "</body></html>"


if __name__ == "__main__":
    main()
