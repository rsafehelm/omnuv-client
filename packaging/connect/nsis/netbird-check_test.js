// Run the Windows predicate with an in-memory WMI inventory.
const assert = require('node:assert/strict')
const fs = require('node:fs')
const vm = require('node:vm')
const context = vm.createContext({})
vm.runInContext(fs.readFileSync(__dirname + '/netbird-check.js', 'utf8'), context)
function detected(service, processName) {
    const inventory = { Win32_Service: service, Win32_Process: processName }
    return context.foreignAgent({ ExecQuery(query) {
        const [, table, name] = /^SELECT Name FROM (Win32_Service|Win32_Process) WHERE Name='([^']+)'$/.exec(query)
        return { Count: Number(inventory[table].toLowerCase() === name.toLowerCase()) }
    } })
}
assert.equal(detected('Netbird', ''), true)
assert.equal(detected('', 'netbird.exe'), true)
assert.equal(detected('OnvTunnel', 'onvtunneld.exe'), false)
assert.equal(detected('NetbirdTest', 'netbird-ui.exe'), false)
