<template>
  <scroller class="screen" scroll-direction="vertical">
    <text class="back" @click="$page.finish()">‹ Dashboard</text><text class="title">Diagnostics</text>
    <text class="sub">Ping travels through penmesh0 and the computed next-hop route.</text>
    <div class="route" v-for="route in routes" :key="route.destination" @click="selected=route.destination">
      <text class="route-title">Node {{ route.destination }}</text><text class="route-sub">via {{ route.nextHop }} · cost {{ route.cost }}</text>
    </div>
    <text class="run" @click="run">Ping selected node {{ selected || '—' }}</text>
    <text class="output">{{ output || 'Select a route, then run ping.' }}</text>
  </scroller>
</template>
<script>
import { penmesh } from 'penmesh'
export default {data(){return{routes:[],selected:0,output:''}},async mounted(){try{this.routes=await penmesh.getRoutes();if(this.routes.length)this.selected=this.routes[0].destination}catch(e){this.output=`${e}`}},methods:{async run(){if(!this.selected)return;this.output='Running…';try{const r=await penmesh.runPing(this.selected);this.output=r.output||JSON.stringify(r)}catch(e){this.output=`${e}`}}}}
</script>
<style lang="less" scoped>
.screen{background-color:#07120f;padding:24px}.back,.route-sub{color:#52d6a2;font-size:21px}.title{color:#fff;font-size:44px;font-weight:700;margin-top:22px}.sub{color:#8ba99d;font-size:21px;margin:8px 0 24px}.route{padding:16px;background-color:#10261f;border-radius:12px;margin-bottom:8px}.route-title{color:#fff;font-size:24px}.run{background-color:#52d6a2;color:#06120e;padding:16px;border-radius:12px;margin-top:20px;font-size:22px}.output{color:#c7e3d8;background-color:#0b1915;padding:18px;margin-top:14px;font-size:18px;line-height:26px}
</style>
