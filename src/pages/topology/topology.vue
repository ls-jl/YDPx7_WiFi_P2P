<template>
  <scroller class="screen" scroll-direction="vertical">
    <text class="back" @click="$page.finish()">‹ Dashboard</text>
    <text class="title">Live topology</text>
    <text class="sub">Full link-state graph · ETX cost</text>
    <div class="self"><text class="node">SELF {{ topology.self || '—' }}</text></div>
    <div class="link" v-for="edge in topology.links || []" :key="`${edge.from}-${edge.to}`">
      <text class="endpoint">{{ edge.from }}</text><div class="line"></div>
      <text class="cost">{{ edge.cost }}</text><div class="line"></div><text class="endpoint">{{ edge.to }}</text>
    </div>
    <text class="empty" v-if="!(topology.links || []).length">No active links</text>
  </scroller>
</template>
<script>
import { penmesh } from 'penmesh'
export default { data(){return{topology:{},token:0}}, async mounted(){this.token=penmesh.on('topology',()=>this.load());await this.load()}, beforeDestroy(){if(this.token)penmesh.off(this.token)}, methods:{async load(){try{this.topology=await penmesh.getTopology()}catch(e){this.topology={}}}} }
</script>
<style lang="less" scoped>
.screen{background-color:#07120f;padding:24px}.back,.cost{color:#52d6a2;font-size:21px}.title{color:#fff;font-size:44px;font-weight:700;margin-top:22px}.sub,.empty{color:#8ba99d;font-size:21px;margin-top:8px}.self{align-items:center;margin:34px}.node,.endpoint{background-color:#173a2e;color:#effff8;padding:16px;border-radius:40px;font-size:22px}.link{flex-direction:row;align-items:center;margin:12px}.line{height:2px;background-color:#3d715f;flex:1}.cost{margin:0 10px}
</style>
