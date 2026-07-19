<template>
  <scroller class="screen" scroll-direction="vertical" show-scrollbar="false">
    <div class="hero">
      <text class="eyebrow">PENMESH / OFFLINE</text>
      <text class="title">{{ status.running ? (status.txEnabled ? 'Mesh online' : 'Mesh ready') : 'Mesh offline' }}</text>
      <text class="sub">{{ status.ip || '10.42.—.—' }} · Node {{ status.nodeId || '—' }} · CH149</text>
    </div>
    <div class="actions">
      <text class="primary" @click="startMesh">{{ busy ? 'Preparing…' : 'Prepare mesh' }}</text>
      <text class="primary" v-if="status.running && !status.txEnabled" @click="enableTx">Enable TX</text>
      <text class="secondary" @click="refresh">Refresh</text>
    </div>
    <text class="error" v-if="error">{{ error }}</text>
    <div class="metrics">
      <div class="metric"><text class="value">{{ neighbors.length }}</text><text class="label">NEIGHBORS</text></div>
      <div class="metric"><text class="value">{{ routes.length }}</text><text class="label">ROUTES</text></div>
      <div class="metric"><text class="value">{{ status.retries || 0 }}</text><text class="label">RETRIES</text></div>
    </div>
    <div class="section">
      <text class="section-title">Direct links</text>
      <div class="row" v-for="peer in neighbors" :key="peer.id">
        <div><text class="row-title">Node {{ peer.id }}</text><text class="row-sub">10.42.{{ peer.id >> 8 }}.{{ peer.id & 255 }}</text></div>
        <div class="link-stats"><text class="rssi">RSSI {{ peer.rssi || '—' }} dBm</text><text class="badge">ETX {{ peer.etx }}</text></div>
      </div>
      <text class="empty" v-if="neighbors.length === 0">Waiting for HELLO beacons…</text>
    </div>
    <div class="nav">
      <text class="nav-item active">Dashboard</text>
      <text class="nav-item" @click="go('topology')">Topology</text>
      <text class="nav-item" @click="go('diag')">Diag</text>
      <text class="nav-item" @click="go('chat')">Chat</text>
    </div>
  </scroller>
</template>

<script>
import { penmesh } from 'penmesh'
export default {
  name: 'dashboard',
  data() { return { status: {}, neighbors: [], routes: [], busy: false, error: '', tokens: [] } },
  mounted() {
    this.tokens.push(penmesh.on('topology', () => this.refresh()))
    this.tokens.push(penmesh.on('status', () => this.refresh()))
    this.tokens.push(penmesh.on('linkStats', link => this.updateLinkStats(link)))
    this.refresh()
  },
  beforeDestroy() { this.tokens.forEach(token => penmesh.off(token)) },
  methods: {
    updateLinkStats(link) {
      let found = false
      this.neighbors = this.neighbors.map(peer => {
        if (peer.id !== link.id) return peer
        found = true
        return Object.assign({}, peer, link)
      })
      if (!found) this.refresh()
    },
    async startMesh() {
      this.busy = true; this.error = ''
      try { this.status = await penmesh.start(`${$workspace}/assets/penmesh`); await this.refresh() }
      catch (err) { this.error = `${err}` }
      this.busy = false
    },
    async refresh() {
      try {
        this.status = await penmesh.getStatus()
        this.neighbors = await penmesh.getNeighbors()
        this.routes = await penmesh.getRoutes()
        this.error = ''
      } catch (err) { this.status = {}; this.neighbors = []; this.routes = [] }
    },
    async enableTx() {
      this.error = ''
      try { await penmesh.enableTx(); await this.refresh() } catch (err) { this.error = `${err}` }
    },
    go(page) { $falcon.navTo(page) },
  },
}
</script>

<style lang="less" scoped>
@import "base.less";
.screen { background-color:#07120f; padding:24px; }
.hero { padding:26px; border-radius:20px; background-color:#10261f; }
.eyebrow,.label { color:#52d6a2; font-size:18px; letter-spacing:2px; }
.title { color:#f2fff9; font-size:50px; font-weight:700; margin-top:8px; }
.sub,.row-sub,.empty { color:#8ba99d; font-size:22px; margin-top:8px; }
.actions,.metrics,.nav { flex-direction:row; margin-top:18px; }
.primary,.secondary { padding:14px 22px; border-radius:12px; font-size:22px; margin-right:12px; }
.primary { background-color:#52d6a2; color:#06120e; }.secondary { background-color:#18342b;color:#dff8ee; }
.error { color:#ff8d82; font-size:20px; margin-top:12px; }
.metric { flex:1; background-color:#0d1d18; border-radius:14px; padding:18px; margin-right:10px; }
.value { color:#fff; font-size:38px; font-weight:700; }.section { margin-top:24px; }
.section-title { color:#fff; font-size:28px; font-weight:600; margin-bottom:12px; }
.row { flex-direction:row; justify-content:space-between; align-items:center; padding:16px; margin-bottom:8px; border-radius:12px; background-color:#0d1d18; }
.row-title { color:#eefbf6; font-size:24px; }.badge { color:#52d6a2; font-size:20px; }
.link-stats { align-items:flex-end; }.rssi { color:#f2fff9; font-size:22px; margin-bottom:4px; }
.nav { justify-content:space-around; padding:16px; background-color:#0d1d18; border-radius:14px; margin-bottom:20px; }
.nav-item { color:#7d998e; font-size:20px; }.active { color:#52d6a2; }
</style>
