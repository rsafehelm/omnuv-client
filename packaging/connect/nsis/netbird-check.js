// The MSI and NSIS installers run this before they change the device.
// Only read the service and process inventories. Never invoke netbird.exe.
function foreignAgent(wmi) {
    return wmi.ExecQuery("SELECT Name FROM Win32_Service WHERE Name='NetBird'").Count > 0 ||
           wmi.ExecQuery("SELECT Name FROM Win32_Process WHERE Name='netbird.exe'").Count > 0;
}

// Windows Installer calls this function from the embedded script.
function checkInstall() {
    if (foreignAgent(GetObject("winmgmts:root\\cimv2"))) {
        Session.Property("ONVFOREIGNNETBIRD") = "1";
    }
    return 1; // msiDoActionStatusSuccess
}

// The NSIS installer runs the same script through cscript.
if (typeof WScript !== "undefined") {
    try {
        WScript.Quit(foreignAgent(GetObject("winmgmts:root\\cimv2")) ? 1 : 0);
    } catch (error) {
        WScript.Echo("Cannot check for NetBird: " + error.message);
        WScript.Quit(2);
    }
}
