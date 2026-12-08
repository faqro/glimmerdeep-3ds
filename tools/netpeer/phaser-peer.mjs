// A stand-in for the Phaser version's MultiplayerSystem, built on the UNMODIFIED Trystero 0.27.0 packages: same appId, "gd-<code>"
// rooms, action names, lobby/relay/start protocol and JSON payloads (see ../../../glimmerdeep/src/systems/MultiplayerSystem.ts).
// It lets the 3DS build be tested against real Trystero without a browser.
//
//   node phaser-peer.mjs --role host   --relay ws://127.0.0.1:7447 [--code ABCD] [--auto-start]
//   node phaser-peer.mjs --role client --relay ws://127.0.0.1:7447 --code ABCD
//   options: --backend nostr|mqtt (default nostr)  --name Browser  --palette cyan  --seconds 120  --seed 12345  --level 0
//            --enemy      (as room authority, publish one moving enemy in the start room through rsync)
//            --hit        (send an enemy_hit interact for that enemy once the 3DS player is in the room)
import { RTCPeerConnection } from './rtc-shim.mjs'
import { joinRoom as joinNostr } from 'trystero'
import { joinRoom as joinMqtt } from '@trystero-p2p/mqtt'

const argv = process.argv.slice(2)
const opt = (n, d) => { const i = argv.indexOf('--' + n); return i >= 0 && argv[i + 1] && !argv[i + 1].startsWith('--') ? argv[i + 1] : d }
const flag = n => argv.includes('--' + n)

const role = opt('role', 'client')
const backend = opt('backend', 'nostr')
const relay = opt('relay', undefined)
const seconds = Number(opt('seconds', 120))
const name = opt('name', 'Browser')
let palette = opt('palette', 'cyan')
let seed = Number(opt('seed', 20261202))
let levelIndex = Number(opt('level', 0))
const code = (opt('code', '') || (() => { const c = 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789'; let s = ''; for (let i = 0; i < 4; i++) s += c[Math.floor(Math.random() * c.length)]; return s })()).toUpperCase()
const isHostInitial = role === 'host'

const t0 = Date.now()
const stamp = () => ((Date.now() - t0) / 1000).toFixed(1).padStart(6)
const out = (...a) => console.log(`[${stamp()}] `, ...a)

const baseConfig = {
  appId: 'glimmerdeep-roguelike-v1',
  trickleIce: false,
  rtcPolyfill: RTCPeerConnection,
  rtcConfig: { iceServers: [{ urls: 'stun:stun.l.google.com:19302' }] },
  relayConfig: relay ? { urls: relay.split(','), redundancy: relay.split(',').length } : undefined,
}
const room = (backend === 'mqtt' ? joinMqtt : joinNostr)(baseConfig, `gd-${code}`)
const selfId = room.selfId ?? (await room.getSelf()).peerId // Trystero 0.27 resolves the peer id asynchronously
out(`${role} ${name} peerId ${selfId.slice(0, 8)} room gd-${code} (${backend})`)
console.log(`CODE ${code}`)

let mode = isHostInitial ? 'host' : 'client'
const joinedAt = isHostInitial ? 0 : Date.now()
const players = new Map() // peerId -> LobbyPlayerInfo
const directPeers = new Set()
const lastSeen = new Map()
players.set(selfId, { peerId: selfId, uid: 'u_mock_' + name, name, paletteId: palette, ready: isHostInitial || flag('auto-ready'), isHost: isHostInitial, joinedAt })

const mk = n => { const a = room.makeAction(n); return [(d, o) => a.send(d, o).catch(() => {}), cb => a.onMessage((d, ctx) => cb(d, ctx.peerId))] }
const lobbyAct = mk('lobby'), startAct = mk('start'), playerAct = mk('pstate'), worldAct = mk('wsync'), roomSyncAct = mk('rsync')
const attackAct = mk('attack'), interactAct = mk('interact'), playAgainAct = mk('playagain'), chatAct = mk('chat'), relayAct = mk('relay')

const sendLobby = (data, target) => lobbyAct[0](data, target ? { target } : undefined)
const sendLobbySelf = () => { const s = players.get(selfId); if (s) lobbyAct[0](s) }

lobbyAct[1]((info, peerId) => {
  lastSeen.set(peerId, Date.now())
  if (peerId === selfId) return
  const isNew = !players.has(peerId)
  players.set(peerId, { ...info, peerId })
  if (isNew) out(`lobby: ${info.name} (${info.paletteId}) joined, host=${info.isHost}`)
  const me = players.get(selfId)
  if (me && info.paletteId === me.paletteId && mode !== 'host' && (info.isHost || selfId > peerId)) {
    palette = palette === 'cyan' ? 'rose' : 'cyan'; me.paletteId = palette; sendLobbySelf()
  }
})
startAct[1]((p, peerId) => {
  out(`START seed=${p.seed} levelIndex=${p.levelIndex} restore=${!!p.restorePlayer}`)
  started = true
})
let started = false
let lastLevelSeen = null
const stats = { pstate: 0, rsync: 0, wsync: 0, attack: 0, interact: 0 }
let remote3ds = null
playerAct[1]((s, peerId) => {
  stats.pstate++
  remote3ds = { ...s, id: peerId }
  if (stats.pstate === 1 || stats.pstate % 100 === 0) out(`pstate #${stats.pstate} from ${s.name}: room ${s.gx},${s.gy} pos ${s.x?.toFixed?.(1)},${s.y?.toFixed?.(1)} hp ${s.hp}/${s.maxHp} anim ${s.animState} aim ${s.aimAngle?.toFixed?.(2)} inv ${s.inventory?.map(i => i?.id ?? '-').join(',')}`)
})
worldAct[1]((s, peerId) => { stats.wsync++; if (stats.wsync === 1 || stats.wsync % 20 === 0) out(`wsync #${stats.wsync}: level ${s.levelIndex} seed ${s.floorSeed} rooms ${s.roomStates?.length}`) })
roomSyncAct[1]((s, peerId) => {
  stats.rsync++
  if (stats.rsync === 1 || stats.rsync % 100 === 0) out(`rsync #${stats.rsync}: room ${s.gx},${s.gy} cleared=${s.cleared} enemies=${s.enemies?.length} projs=${s.projectiles?.length}`)
  enemiesFrom3ds = s
  if (!adoptJoined && s.enemies?.length) adopted = { gx: s.gx, gy: s.gy, enemies: s.enemies.map(e => ({ ...e })) }
})
let enemiesFrom3ds = null
let adopted = null // the enemies of the last room the 3DS simulated: --adopt lets the mock take over that room's authority
let adoptJoined = false
const authorityHit = (e) => {
  const en = adopted?.enemies.find(x => x.uid === e.targetId && x.alive !== false)
  if (!en) return
  en.hp -= e.uses ?? 1
  out(`adopted enemy ${en.uid} hp ${en.hp}`)
  if (en.hp <= 0) {
    en.alive = false
    interactAct[0]({ peerId: selfId, gx: adopted.gx, gy: adopted.gy, kind: 'drop', targetId: 'sh_mock_' + (++dropSeq), lootKind: 'shard', amount: 3, x: Math.round(en.x), y: Math.round(en.y) })
    out('adopted enemy killed -> drop sent')
  }
}
import { existsSync, readFileSync, unlinkSync } from 'node:fs'
import { tmpdir } from 'node:os'
setInterval(() => {
  const f = tmpdir() + '/mock.cmd'
  if (!existsSync(f)) return
  const cmd = readFileSync(f, 'utf8').trim(); unlinkSync(f)
  out(`command: ${cmd}`)
  if (cmd === 'join' && adopted) adoptJoined = true
  else if (cmd === 'leave') adoptJoined = false
  else if (cmd.startsWith('level ')) { levelIndex = Number(cmd.split(' ')[1]); seed = 555000 + levelIndex; startAct[0]({ seed, levelIndex }) }
  else if (cmd === 'hit') {
    const en = enemiesFrom3ds?.enemies?.[0]
    if (en) { out(`hit ${en.uid} (hp now ${en.hp}, ${enemiesFrom3ds.enemies.length} listed)`); interactAct[0]({ peerId: selfId, gx: enemiesFrom3ds.gx, gy: enemiesFrom3ds.gy, kind: 'enemy_hit', targetId: en.uid, uses: 1, x: 100 }) }
  } else if (cmd === 'pickup') {
    interactAct[0]({ peerId: selfId, gx: lastDrop?.gx ?? 0, gy: lastDrop?.gy ?? 2, kind: 'pickup', targetId: lastDrop?.targetId })
  } else if (cmd === 'down') { mockDowned = true } else if (cmd === 'up') { mockDowned = false }
  else if (cmd === 'revive') interactAct[0]({ peerId: selfId, gx: remote3ds?.gx ?? 0, gy: remote3ds?.gy ?? 2, kind: 'revive', targetId: remote3ds?.id, amount: 6, itemId: 'revive_totem' })
  else if (cmd.startsWith('attack ')) { const w = cmd.split(' ')[1]; const g = mirrorRoom(); const t = tick * 0.045; attackAct[0]({ peerId: selfId, gx: g.gx, gy: g.gy, x: 88 + Math.cos(t) * 30, y: 88 + Math.sin(t) * 30, angle: Number(cmd.split(' ')[2] ?? 3.14), weaponId: w }) }
  else if (cmd === 'gameover') interactAct[0]({ peerId: selfId, gx: 0, gy: 2, kind: 'game_over' })
  else if (cmd === 'credits') interactAct[0]({ peerId: selfId, gx: 0, gy: 2, kind: 'game_over', itemId: 'credits' })
  else if (cmd === 'drop') interactAct[0]({ peerId: selfId, gx: remote3ds?.gx ?? 0, gy: remote3ds?.gy ?? 2, kind: 'drop', targetId: 'drop_mock_' + (++dropSeq), lootKind: 'item', itemId: 'heartdew_potion', uses: 1, x: 100, y: 100 })
}, 500)
let lastDrop = null
let mockDowned = false
attackAct[1]((a, peerId) => { stats.attack++; out(`attack from ${peerId.slice(0, 6)}: weapon ${a.weaponId} angle ${a.angle?.toFixed?.(2)} room ${a.gx},${a.gy}`) })
interactAct[1]((e, peerId) => {
  stats.interact++
  out(`interact ${e.kind} ${JSON.stringify(e)}`)
  if (e.kind === 'drop') lastDrop = e
  if (e.kind === 'enemy_hit' && adoptJoined) authorityHit(e)
  if (e.kind === 'enemy_hit' && flag('enemy') && e.targetId === curEnemyUid() && enemyHp > 0) {
    enemyHp -= e.uses ?? 1
    if (enemyHp <= 0) {
      enemyHp = 0
      const g = mirrorRoom()
      interactAct[0]({ peerId: selfId, gx: g.gx, gy: g.gy, kind: 'drop', targetId: 'sh_mock_' + (++dropSeq), lootKind: 'shard', amount: 3, x: 120, y: 88 })
      out('enemy killed -> drop sent')
    }
  }
})
playAgainAct[1](() => out('playagain'))
chatAct[1]((m) => out(`chat ${m.sender}: ${m.text}`))
relayAct[1]((env, peerId) => out(`relay env ch=${env.ch} from=${env.from?.slice?.(0, 6)} to=${env.to} ttl=${env.ttl}`))

room.onPeerJoin(ctx => { const peerId = typeof ctx === 'string' ? ctx : ctx.peerId;
  directPeers.add(peerId); lastSeen.set(peerId, Date.now())
  out(`peer joined ${peerId.slice(0, 8)}`)
  const me = players.get(selfId); if (me) lobbyAct[0](me, { target: peerId })
})
room.onPeerLeave(ctx => { const peerId = typeof ctx === 'string' ? ctx : ctx.peerId;
  directPeers.delete(peerId); players.delete(peerId)
  out(`peer left ${peerId.slice(0, 8)}`)
})
room.onError?.(e => out('ERROR', e.code ?? e))

// ---- host behaviour: start when everyone is ready, then stream world state ----
const autoStart = flag('auto-start')
let startSent = false
setInterval(() => {
  sendLobbySelf()
  if (mode === 'host' && autoStart && !startSent && players.size > 1 && [...players.values()].every(p => p.ready)) {
    startSent = true
    out(`all ready: starting (seed ${seed}, level ${levelIndex})`)
    startAct[0]({ seed, levelIndex })
    started = true
  }
}, 2000)

const snapshot = t => ({
  id: selfId, name, paletteId: palette, petId: null, gx: mirrorRoom().gx, gy: mirrorRoom().gy,
  x: 88 + Math.cos(t) * 30, y: 88 + Math.sin(t) * 30, vx: -Math.sin(t) * 30, vy: Math.cos(t) * 30, aimAngle: t % 6.28,
  hp: 16, maxHp: 16, shield: 0, stamina: 4, maxStamina: 4, shards: 3, downed: mockDowned, downedTimerMs: mockDowned ? 15000 : 0, dodging: false, activeSlot: 0,
  inventory: [{ instanceId: 'itm_1_1', id: 'moonblade', name: 'Moonblade', category: 'weapon', rarity: 'common', description: 'Fast slash', uses: 30, maxUses: 30, iconKey: 'item_moonblade' }, null, null],
  statusEffects: [], inExitReady: false, animState: 'walk', flipX: false,
})
let tick = 0
setInterval(() => {
  if (!started && !flag('always-stream')) return
  tick++
  const t = tick * 0.045
  playerAct[0](snapshot(t))
  if (mode === 'host' && tick % 6 === 0) {
    const inRoom = remote3ds && remote3ds.gx === 0 && remote3ds.gy === 2
    worldAct[0]({
      levelIndex, floorSeed: seed, modifier: 'none', hostGx: 0, hostGy: 2,
      players: [snapshot(t), ...(remote3ds ? [remote3ds] : [])],
      lobbyPlayers: [...players.values()],
      roomStates: [{ gx: 0, gy: 2, visited: true, cleared: false, doorsLocked: false, secretRevealed: false, enemies: [], loot: [] }],
    })
  }
  if (adoptJoined && adopted && mode === 'host') {
    roomSyncAct[0]({
      gx: adopted.gx, gy: adopted.gy, cleared: adopted.enemies.every(e => e.alive === false), doorsLocked: !adopted.enemies.every(e => e.alive === false),
      enemies: adopted.enemies.filter(e => e.alive !== false).map(e => ({ uid: e.uid, x: e.x + Math.cos(t + e.x) * 6, y: e.y + Math.sin(t + e.y) * 6, vx: 0, vy: 0, hp: e.hp, alive: true })),
      projectiles: [],
    })
  } else if (flag('enemy') && mode === 'host') {
    const g = mirrorRoom()
    roomSyncAct[0]({
      gx: g.gx, gy: g.gy, cleared: false, doorsLocked: false,
      enemies: enemyHp > 0 ? [{ uid: curEnemyUid(), x: 120 + Math.cos(t) * 20, y: 88 + Math.sin(t) * 20, vx: 0, vy: 0, hp: enemyHp, alive: true }] : [],
      projectiles: enemyHp > 0 && flag('shoot') ? [{ uid: 'mockp_' + Math.floor(t * 2), gx: g.gx, gy: g.gy, x: 120 + Math.cos(t) * 20 - ((tick * 3) % 60), y: 88 + Math.sin(t) * 20, vx: -60, vy: 0, color: 0xff5d8f, fromPlayer: false, ownerId: 'enemy', damage: 1, textureKey: 'proj_orb' }] : [],
    })
  }
}, 45)
let enemyHp = 4
let dropSeq = 0
const mirrorRoom = () => adoptJoined && adopted ? { gx: adopted.gx, gy: adopted.gy } : flag('mirror-room') && remote3ds ? { gx: remote3ds.gx, gy: remote3ds.gy } : { gx: 0, gy: 2 }
const curEnemyUid = () => { const g = mirrorRoom(); return `e_${g.gx}_${g.gy}_0` }

setInterval(() => {
  if (flag('hit') && remote3ds && remote3ds.gx === 0 && remote3ds.gy === 2) {
    interactAct[0]({ peerId: selfId, gx: 0, gy: 2, kind: 'enemy_hit', targetId: 'e_0_2_0', uses: 1, x: 100 })
  }
}, 3000)

setTimeout(() => {
  out(`summary: ${JSON.stringify(stats)} players=${[...players.values()].map(p => p.name).join(',')}`)
  room.leave()
  process.exit(0)
}, seconds * 1000)
