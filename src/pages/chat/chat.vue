<template>
  <div class="screen">
    <div class="header">
      <text class="back" @click="$page.finish()">‹ Dashboard</text>
      <text class="title">Mesh chat</text>
      <text class="peer" @click="cyclePeer">To {{ selected || 'waiting…' }} ›</text>
    </div>

    <scroller class="messages" scroll-direction="vertical" show-scrollbar="false">
      <div v-if="messages.length === 0" class="empty">
        <text class="empty-title">No messages yet</text>
        <text class="empty-sub">Choose a peer and send a hello.</text>
      </div>
      <div
        class="bubble"
        :class="item.mine ? 'bubble-mine' : 'bubble-peer'"
        v-for="item in messages"
        :key="item.id"
      >
        <text class="meta">{{ item.from }}</text>
        <text class="body">{{ item.text }}</text>
      </div>
      <text ref="messageEnd" class="message-end"> </text>
    </scroller>

    <div class="composer">
      <text class="draft">{{ draft }}</text>
      <text class="status" v-if="notice">{{ notice }}</text>
      <div class="send" :class="(!selected || sending) ? 'send-disabled' : ''" @click="send">
        <text class="send-label" :class="(!selected || sending) ? 'send-label-disabled' : ''">{{ sending ? 'Sending…' : 'Send' }}</text>
      </div>
    </div>
  </div>
</template>

<script>
import { penmesh } from 'penmesh'

export default {
  data() {
    return {
      peers: [],
      selected: 0,
      draft: 'Hello from PenMesh',
      messages: [],
      token: null,
      nextMessageId: 1,
      sending: false,
      lastSendAt: 0,
      notice: '',
    }
  },
  async mounted() {
    this.token = penmesh.on('message', message => {
      this.addMessage(`Node ${message.from}`, message.text || '', false)
    })
    await this.refreshPeers()
  },
  beforeDestroy() {
    if (this.token !== null) penmesh.off(this.token)
    this.token = null
  },
  methods: {
    async refreshPeers() {
      try {
        this.peers = await penmesh.getRoutes()
        if (!this.peers.some(peer => peer.destination === this.selected)) {
          this.selected = this.peers.length ? this.peers[0].destination : 0
        }
        this.notice = this.selected ? '' : 'No route'
      } catch (error) {
        this.peers = []
        this.selected = 0
        this.notice = 'Mesh offline'
      }
    },
    cyclePeer() {
      if (!this.peers.length) {
        this.refreshPeers()
        return
      }
      const current = this.peers.findIndex(peer => peer.destination === this.selected)
      this.selected = this.peers[(current + 1) % this.peers.length].destination
      this.notice = ''
    },
    addMessage(from, text, mine) {
      this.messages.push({ id: this.nextMessageId++, from, text, mine })
      if (this.messages.length > 100) this.messages.shift()
      this.$nextTick(this.scrollToBottom)
    },
    scrollToBottom() {
      const target = this.$refs.messageEnd
      if (target && this.$page && this.$page.$dom) {
        this.$page.$dom.scrollToElement(target, { offset: 0, animated: true })
      }
    },
    async send() {
      const now = Date.now()
      if (this.sending || now - this.lastSendAt < 800) return
      this.lastSendAt = now
      if (!this.selected) {
        this.notice = 'Select a reachable peer'
        await this.refreshPeers()
        return
      }
      this.sending = true
      this.notice = ''
      try {
        await penmesh.sendMessage(this.selected, this.draft)
        this.addMessage('Me', this.draft, true)
      } catch (error) {
        this.notice = 'Send failed'
        this.addMessage('Error', `${error}`, false)
      }
      this.sending = false
    },
  },
}
</script>

<style lang="less" scoped>
.screen { width:936px; height:280px; background-color:#07120f; padding:10px 12px; }
.header { width:912px; height:36px; flex-direction:row; align-items:center; }
.back { width:150px; color:#52d6a2; font-size:18px; }
.title { flex:1; color:#fff; font-size:30px; font-weight:700; }
.peer { color:#8ba99d; font-size:18px; padding:6px 10px; background-color:#0d1d18; border-radius:9px; }
.messages { width:912px; height:160px; margin-top:6px; margin-bottom:6px; padding:8px; background-color:#091813; border-radius:12px; }
.empty { width:896px; height:140px; justify-content:center; align-items:center; }
.empty-title { color:#dff8ee; font-size:23px; }
.empty-sub { color:#6f9184; font-size:17px; margin-top:5px; }
.bubble { max-width:720px; padding:8px 12px; border-radius:12px; margin-bottom:6px; }
.bubble-peer { align-self:flex-start; background-color:#10261f; }
.bubble-mine { align-self:flex-end; background-color:#174b3b; }
.meta { color:#52d6a2; font-size:14px; }
.body { color:#f3fff9; font-size:20px; margin-top:2px; }
.message-end { height:1px; font-size:1px; color:#091813; }
.composer { width:912px; height:42px; flex-direction:row; align-items:center; }
.draft { flex:1; height:42px; background-color:#0d1d18; color:#c7ded5; padding:10px 12px; border-radius:10px; font-size:18px; }
.status { color:#ff9b91; font-size:16px; margin-left:10px; }
.send { width:104px; height:42px; background-color:#52d6a2; border-radius:10px; margin-left:10px; justify-content:center; align-items:center; }
.send-label { color:#06120e; font-size:18px; }
.send-disabled { background-color:#27473c; }
.send-label-disabled { color:#78958a; }
</style>
