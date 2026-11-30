"""Check imports against the October 14 Windows MSI and our C++ registrations."""
import re
import sys
from pathlib import Path
from xml.etree import ElementTree

# Directory and plugin tables in Omnuv.msi, SHA-256 d62ff5e413b9de5bb6715171edb3b0197d7f6771d9ac6a5942b8532718fd99d7.
WINDOWS_MODULES = set("""
QML QtQml QtQml.Models QtQml.WorkerScript QtQuick QtQuick.Controls
QtQuick.Controls.Basic QtQuick.Controls.Basic.impl QtQuick.Controls.FluentWinUI3
QtQuick.Controls.FluentWinUI3.impl QtQuick.Controls.Fusion QtQuick.Controls.Fusion.impl
QtQuick.Controls.Material QtQuick.Controls.Material.impl QtQuick.Controls.impl
QtQuick.Effects QtQuick.Layouts QtQuick.Shapes QtQuick.Templates QtQuick.Window
""".split())

root = Path("app/omnuv")
registered = set()
for source in (Path("app/main.cpp"), root / "omnuvsession.cpp"):
    registered.update(re.findall(r'qmlRegister\w+<[^>]+>\(\s*"([\w.]+)"', source.read_text()))
resources = {entry.get("alias", entry.text)
             for entry in ElementTree.parse(root / "omnuv.qrc").iterfind(".//file")}
# Only the QML header may contain imports. Consume complete directives, including
# quoted relative script paths. Comments may precede or separate directives.
trivia = re.compile(r"(?:\s+|//[^\n]*|/\*.*?\*/|;)+", re.DOTALL)
directive = re.compile(r"""import\s+(?:"([^"]+)"|'([^']+)'|([\w.]+))""")
errors = []
paths = [Path(name) for name in sys.argv[1:]] or sorted(root.rglob("*.qml"))
for path in paths:
    header = path.read_text()
    while header:
        space = trivia.match(header)
        if space:
            header = header[space.end():]
        if re.match(r"pragma\s", header):
            header = re.sub(r"^pragma[^;\n]+", "", header, count=1)
            continue
        if not re.match(r"import\b", header):
            break
        match = directive.match(header)
        if not match:
            errors.append(f"{path}: cannot read import {header.splitlines()[0]}")
            break
        first, second, module = match.groups()
        if module and module not in WINDOWS_MODULES | registered:
            errors.append(f"{path}: {module} is missing from the Windows bundle")
        if not module:
            local = path.parent.relative_to(root) / (first or second)
            if local.as_posix() not in resources:
                errors.append(f"{path}: {local} is missing from omnuv.qrc")
        header = re.sub(r"^[^;\n]*", "", header[match.end():], count=1)
if errors:
    sys.exit("\n".join(errors))
