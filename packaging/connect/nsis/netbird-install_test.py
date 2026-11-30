"""Verify both Windows entry points reach the checked-in WMI preflight."""
import re
from pathlib import Path
from xml.etree import ElementTree as ET

source = Path("packaging/connect/nsis/omnuv-connect.nsi").read_text()
init = re.search(r"^Function \.onInit\n(.*?)^FunctionEnd", source, re.S | re.M).group(1)
check = r'File /oname=$PLUGINSDIR\netbird-check.js "netbird-check.js"'
call = r'cscript.exe" //nologo "$PLUGINSDIR\netbird-check.js"'
assert init.index(check) < init.index(call) < init.index("Pop $0") < init.index('${If} $0 != 0') < init.index("Abort")

wix = ET.parse("wix/Omnuv/Product.wxs")
def element(tag, key, value):
    item = wix.find(f".//{{*}}{tag}[@{key}='{value}']")
    assert item is not None, f"missing WiX {tag} for {value}"
    return item.attrib

binary = element("Binary", "Id", "NetBirdCheck")
assert binary["SourceFile"] == r"$(var.ConnectDir)\nsis\netbird-check.js"
check = element("CustomAction", "Id", "CheckNetBird")
assert (check["BinaryRef"], check["JScriptCall"], check["Return"]) == ("NetBirdCheck", "checkInstall", "check")
check = element("Custom", "Action", "CheckNetBird")
assert check["Before"] == "RefuseNetBird" and check["Condition"] == 'NOT (REMOVE~="ALL")'
refuse = element("Custom", "Action", "RefuseNetBird")
assert refuse["Before"] == "InstallInitialize" and refuse["Condition"] == 'ONVFOREIGNNETBIRD AND NOT (REMOVE~="ALL")'
assert "NetBird" in element("CustomAction", "Id", "RefuseNetBird")["Error"]
