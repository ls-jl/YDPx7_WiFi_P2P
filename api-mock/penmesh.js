let token = 0
const handlers = {}
const peers = [{ id: 4660, rssi: -48, etx: 1.08, pdr: 0.98 }, { id: 9029, rssi: -67, etx: 1.34, pdr: 0.91 }]
const routes = [{ destination: 4660, nextHop: 4660, cost: 1.08 }, { destination: 9029, nextHop: 4660, cost: 2.42 }]
export const penmesh = {
  async start() { return this.getStatus() }, async stop() { return true },
  async getStatus() { return { running: true, txEnabled: true, nodeId: 4919, ip: '10.42.19.55', txFrames: 2841, rxFrames: 2730, retries: 11 } },
  async getNeighbors() { return peers }, async getRoutes() { return routes },
  async getTopology() { return { self: 4919, links: peers.map(p => ({ from: 4919, to: p.id, cost: p.etx })) } },
  async sendMessage(destination, text) { setTimeout(() => Object.values(handlers).forEach(h => h.topic === 'message' && h.cb({ from: destination, text: `ACK: ${text}` })), 300); return true },
  async setChannel(channel) { return { channel } },
  async enableTx() { return true },
  async runPing(id) { return { ok: true, output: `PING 10.42.${id >> 8}.${id & 255}\n4 packets transmitted, 4 received, 0% packet loss` } },
  on(topic, cb) { const id = ++token; handlers[id] = { topic, cb }; return id }, off(id) { delete handlers[id] },
}
