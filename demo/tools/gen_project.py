"""Generates demo/demo.vcxproj and its .filters from src/client/client.vcxproj (HB-0568).

The demo compiles the real client and world server sources in place, minus the translation units it replaces, plus
the shared sources both need and the login server's world_link. demo/src/db replaces shared/db/connection.cpp and
database.cpp (the snapshot) and both schema_identity.cpp files. Re-run after the client or server gains or loses a file:

    python demo/tools/gen_project.py
"""

import pathlib
import re
import sys
import uuid
import xml.etree.ElementTree as et

NS = "http://schemas.microsoft.com/developer/msbuild/2003"
Q = "{%s}" % NS

DEMO = pathlib.Path(__file__).resolve().parent.parent
REPO = DEMO.parent
CLIENT = REPO / "src" / "client"
SERVER = REPO / "src" / "server"

# the client TUs the demo replaces with its own (demo/src)
REPLACED = {"main.cpp", "main_menu_screen.cpp"}
# the server TUs left out: its entry point and boot (demo/src/world_host.cpp mirrors app.cpp), the schema hash
# (demo/src/db), and the self-tests
SERVER_LEFT_OUT = {"main.cpp", "app.cpp", "schema_identity.cpp"}
# the login server's inter-server link, which the demo's login link drives
LOGIN = ["world_link.cpp"]
# shared TUs: every one shared.vcxproj compiles, but the two demo/src/db replaces at link time
SHARED_PROJECT = REPO / "src" / "shared" / "shared.vcxproj"
SHARED_REPLACED = {"db/connection.cpp", "db/database.cpp"}
# the demo's own sources, relative to demo/: the glue (src) and the vault
DEMO_DIRS = ("src", "vault")
DEMO_SOURCES = sorted(p.relative_to(DEMO).as_posix() for d in DEMO_DIRS for p in (DEMO / d).rglob("*.cpp"))
DEMO_HEADERS = sorted(p.relative_to(DEMO).as_posix() for d in DEMO_DIRS for p in (DEMO / d).rglob("*.h"))


def shared_sources():
    """(rel, metadata) for every shared TU but the replaced ones; each keeps its own per-file settings, and its object
    file is named for its path, so no two TUs of the four projects share an object name."""
    tree = et.parse(SHARED_PROJECT)
    found = []
    for node in tree.getroot().iter(Q + "ClCompile"):
        include = node.get("Include")
        if include is None:
            continue
        rel = include.replace("\\", "/")
        if rel in SHARED_REPLACED:
            continue
        metadata = "".join(et.tostring(child, encoding="unicode") for child in node
                           if child.tag != Q + "ObjectFileName")
        metadata = re.sub(r"\s+xmlns(:\w+)?=\"[^\"]+\"", "", metadata).replace("ns0:", "")
        found.append((rel, metadata.strip()))
    return found


def server_sources():
    tree = et.parse(SERVER / "server.vcxproj")
    found = []
    for node in tree.getroot().iter(Q + "ClCompile"):
        include = node.get("Include")
        if include is None or include in SERVER_LEFT_OUT:
            continue
        found.append(include)
    return found


# The self-test TUs define the DEF_CLAUDE_TESTING hooks the Debug world calls (tile scans, fire-point notes); a Release
# build makes no such calls, so they build in Debug only.
SELF_TEST_MARK = "self_test"
DEBUG_ONLY = "<ExcludedFromBuild Condition=\"'$(Configuration)'=='Release'\">true</ExcludedFromBuild>"


def server_headers():
    tree = et.parse(SERVER / "server.vcxproj")
    return [n.get("Include") for n in tree.getroot().iter(Q + "ClInclude") if n.get("Include")]


def object_name(prefix, rel):
    return "$(IntDir)%s_%s.obj" % (prefix, re.sub(r"[\\/]", "_", rel)[:-4])


def stable_guid(name):
    return "{%s}" % uuid.uuid5(uuid.NAMESPACE_URL, "hb-demo/" + name)


def client_path(include):
    if include.startswith("$(SolutionDir)"):
        return "$(HbRoot)" + include[len("$(SolutionDir)"):]
    return "$(HbRoot)src\\client\\" + include


def main():
    tree = et.parse(CLIENT / "client.vcxproj")
    compiles = []
    for node in tree.getroot().iter(Q + "ClCompile"):
        include = node.get("Include")
        if include is None or include in REPLACED:
            continue
        metadata = "".join(et.tostring(child, encoding="unicode") for child in node)
        metadata = re.sub(r"\s+xmlns(:\w+)?=\"[^\"]+\"", "", metadata).replace("ns0:", "")
        compiles.append((client_path(include), include, metadata))
    headers = [(client_path(n.get("Include")), n.get("Include"))
               for n in tree.getroot().iter(Q + "ClInclude") if n.get("Include")]

    lines = []
    for path, _, metadata in compiles:
        if metadata.strip():
            lines.append('    <ClCompile Include="%s">%s</ClCompile>' % (path, metadata.strip()))
        else:
            lines.append('    <ClCompile Include="%s" />' % path)
    shared = shared_sources()
    for rel, metadata in shared:
        win = rel.replace("/", "\\")
        lines.append('    <ClCompile Include="$(HbRoot)src\\shared\\%s"><ObjectFileName>%s</ObjectFileName>%s</ClCompile>'
                     % (win, object_name("shared", win), metadata))
    servers = server_sources()
    for rel in servers:
        gate = DEBUG_ONLY if SELF_TEST_MARK in rel else ""
        lines.append('    <ClCompile Include="$(HbRoot)src\\server\\%s"><ObjectFileName>%s</ObjectFileName>%s</ClCompile>'
                     % (rel, object_name("server", rel), gate))
    for rel in LOGIN:
        lines.append('    <ClCompile Include="$(HbRoot)src\\loginserver\\%s"><ObjectFileName>%s</ObjectFileName>'
                     '</ClCompile>' % (rel, object_name("login", rel)))
    for name in DEMO_SOURCES:
        win = name.replace("/", "\\")
        lines.append('    <ClCompile Include="%s"><ObjectFileName>%s</ObjectFileName></ClCompile>'
                     % (win, object_name("demo", win)))
    include_lines = ['    <ClInclude Include="%s" />' % p for p, _ in headers]
    include_lines += ['    <ClInclude Include="$(HbRoot)src\\server\\%s" />' % h for h in server_headers()]
    include_lines += ['    <ClInclude Include="%s" />' % n.replace("/", "\\") for n in DEMO_HEADERS]

    template = (DEMO / "tools" / "demo.vcxproj.in").read_text(encoding="utf-8")
    project = template.replace("@COMPILES@", "\n".join(lines)).replace("@INCLUDES@", "\n".join(include_lines))
    (DEMO / "demo.vcxproj").write_text(project, encoding="utf-8")

    # filters: the client's own grouping under helbreath\client, shared under engine\shared, demo under helbreath\demo
    ftree = et.parse(CLIENT / "client.vcxproj.filters")
    client_filter = {}
    for node in ftree.getroot():
        for child in node:
            filt = child.find(Q + "Filter")
            if child.get("Include") and filt is not None:
                client_filter[child.get("Include")] = filt.text
    entries = []
    names = set()

    def add(kind, path, filt):
        entries.append((kind, path, filt))
        if filt is None:
            return
        parts = filt.split("\\")
        for i in range(1, len(parts) + 1):
            names.add("\\".join(parts[:i]))

    for path, include, _ in compiles:
        add("ClCompile", path, client_filter.get(include, "application\\client"))
    for path, include in headers:
        add("ClInclude", path, client_filter.get(include, "application\\client"))
    for rel, _ in shared:
        folder = rel.split("/")[0]
        add("ClCompile", "$(HbRoot)src\\shared\\" + rel.replace("/", "\\"), "engine\\shared\\" + folder)
    for rel in servers:
        add("ClCompile", "$(HbRoot)src\\server\\" + rel, server_filter(rel))
    for rel in server_headers():
        add("ClInclude", "$(HbRoot)src\\server\\" + rel, server_filter(rel))
    for rel in LOGIN:
        add("ClCompile", "$(HbRoot)src\\loginserver\\" + rel, "application\\loginserver")
    for name in DEMO_SOURCES:
        add("ClCompile", name.replace("/", "\\"), demo_filter(name))
    for name in DEMO_HEADERS:
        add("ClInclude", name.replace("/", "\\"), demo_filter(name))

    out = ['<?xml version="1.0" encoding="utf-8"?>',
           '<Project ToolsVersion="4.0" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">',
           '  <ItemGroup>']
    for name in sorted(names):
        out.append('    <Filter Include="%s">\n      <UniqueIdentifier>%s</UniqueIdentifier>\n    </Filter>'
                   % (name, stable_guid(name)))
    out.append('  </ItemGroup>')
    out.append('  <ItemGroup>')
    for kind, path, filt in entries:
        if filt is None:
            out.append('    <%s Include="%s" />' % (kind, path))
            continue
        out.append('    <%s Include="%s">\n      <Filter>%s</Filter>\n    </%s>' % (kind, path, filt, kind))
    out.append('  </ItemGroup>')
    out.append('</Project>')
    (DEMO / "demo.vcxproj.filters").write_text("\n".join(out) + "\n", encoding="utf-8")
    print("demo.vcxproj: %d client + %d server + %d login + %d shared + %d demo sources"
          % (len(compiles), len(servers), len(LOGIN), len(shared), len(DEMO_SOURCES)))
    return 0


def server_filter(rel):
    folder = rel.replace("/", "\\").rsplit("\\", 1)
    return "helbreath\\server" + ("\\" + folder[0] if len(folder) == 2 else "")


def demo_filter(name):
    if name.startswith("vault/"):
        return "engine\\demo\\vault"
    if name.startswith("src/db/"):
        return "engine\\demo\\db"
    if name == "src/main.cpp":
        return None  # the entry point stays unfiltered
    if name.startswith(("src/world_host", "src/login_link")):
        return "application\\demo\\world"
    return "application\\demo\\replaced"


if __name__ == "__main__":
    sys.exit(main())
