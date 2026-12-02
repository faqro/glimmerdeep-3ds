// Local signaling relays for the 3DS test peer (a NIP-01 relay and an MQTT broker over WebSocket), reusing Wiistero's test servers.
//   node relay.mjs [nostrPort]        default Nostr port 7447; the MQTT broker picks a free port (printed)
// A 3DS emulator on the same PC reaches them at ws://127.0.0.1:<port>: put them in net.cfg (nostr_relays= / mqtt_brokers=).
import { startNostrRelay, startMqttBroker } from './local-relays.mjs'

const nostr = await startNostrRelay(Number(process.argv[2] ?? 7447))
const mqtt = await startMqttBroker()
console.log(`nostr relay ${nostr.url}`)
console.log(`mqtt broker ${mqtt.url}`)
