import { randomBytes } from 'node:crypto'
import { existsSync, readFileSync, writeFileSync } from 'node:fs'
import { networkInterfaces } from 'node:os'

const candidates = Object.entries(networkInterfaces()).flatMap(([adapter, addresses]) =>
  addresses.filter(a => a.family === 'IPv4' && !a.internal)
    .map(a => ({ adapter, address: a.address })))
const wireless = candidates.filter(({adapter}) => /wi-?fi|wireless|wlan/i.test(adapter))
const address = process.argv[2] || (wireless.length === 1 ? wireless[0].address
  : candidates.length === 1 ? candidates[0].address : null)
if (!address || !candidates.some(a => a.address === address)) {
  console.table(candidates)
  throw new Error('Choose the PC address on the test network with npm run pair -- <IPv4 address>.')
}
const header = 'firmware/AgroMindBridge/secrets.h'
if (existsSync('.env') || existsSync(header)) {
  throw new Error('Existing pairing files detected. Edit .env and secrets.h directly to keep current settings.')
}
const token = randomBytes(32).toString('hex')
const env = readFileSync('.env.example','utf8')
  .replace(/^DEVICE_MODE=.*$/m,'DEVICE_MODE=push')
  .replace(/^HOST=.*$/m,'HOST=0.0.0.0')
  .replace(/^DEVICE_TOKEN=.*$/m,'DEVICE_TOKEN=' + token)
const settings = readFileSync('firmware/AgroMindBridge/secrets.example.h','utf8')
  .replace('192.168.1.10',address).replace('same-random-token-as-the-server',token)
writeFileSync(header,settings,{flag:'wx',mode:0o600})
writeFileSync('.env',env,{flag:'wx',mode:0o600})
console.log('Pairing files created for http://' + address + ':3030/api/device')
console.log('Enter the test Wi-Fi name and password in ' + header + ' locally, then upload the sketch.')
console.log('The operator dashboard remains restricted to this PC. Restart the server to load the new configuration.')
