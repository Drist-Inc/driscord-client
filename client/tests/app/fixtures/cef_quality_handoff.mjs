import {MediaPlayer} from '/media_player.mjs';
const wait = ms => new Promise(resolve=>setTimeout(resolve,ms));
const until = async predicate => {for(let i=0;i<150;i++){if(predicate())return;await wait(20);}throw Error('decoded frame timeout');};
export async function run() {
  document.getElementById('raw').pause();
  const container=document.createElement('div');document.body.append(container);
  const failure=message=>{document.title='driscord-cef-quality-failed:'+message;};
  const player=new MediaPlayer(container,{error:failure,videoError:failure});
  const source=new URL('/media/file/fixture',location).href;
  const ceiling={width:256,height:144,fps:30};
  player.setSound(0,true);
  player.setVideoPolicy(ceiling,{presentation:'inline',width:256,height:144,fps:30});
  player.load({key:'fixture',url:source,contentType:'application/dash+xml',adaptiveVideo:true},0,true);
  await until(()=>player.phase==='ready'&&player.videoReady);
  player.play();
  const video=player.videoElement,audio=player.element,dash=player.visual.dash;
  if(!player.visual.qualitySwitch?.enabled)throw Error('adapter disabled');
  await until(()=>video.videoWidth===256&&video.currentTime>0.1&&!audio.paused);
  let pauses=0;
  audio.addEventListener('pause',()=>pauses++);
  const audioClock=audio.currentTime;
  const sync=setInterval(()=>player.synchronizeVideo(),50);
  const clock=video.currentTime, nativeFetch=globalThis.fetch;
  let lastFrame=performance.now(),maxGap=0,frames=0,frameCallback=0;
  const frame=now=>{if(now-lastFrame>200)console.info('quality frame gap',now-lastFrame,'clock',video.currentTime,'width',video.videoWidth);maxGap=Math.max(maxGap,now-lastFrame);lastFrame=now;frames++;frameCallback=video.requestVideoFrameCallback(frame);};
  frameCallback=video.requestVideoFrameCallback(frame);
  let downloaded=0, selected=false;
  const select=dash.selectVariantTrack.bind(dash);
  dash.selectVariantTrack=(track,clear,margin)=>{
    if(downloaded<2)throw Error('cleared before compressed ranges ready');
    console.info('quality select ready',performance.now(),'clock',video.currentTime);
    selected=true;select(track,clear,margin);
  };
  globalThis.fetch=async (...args)=>{
    const response=await nativeFetch(...args);
    if(args[1]?.redirect==='error'){
      const before=frames;
      await wait(250);downloaded++;
      if(selected)throw Error('selection raced prefetch');
      if(video.videoWidth!==256||video.paused)throw Error('old picture lost while downloading');
      if(frames-before<3)throw Error('old decoded picture froze during prefetch');
    }
    return response;
  };
  try {
    player.setVideoPolicy(ceiling,{presentation:'picture-in-picture',width:128,height:72,fps:30});
    await until(()=>video.videoWidth===128&&video.currentTime>clock+0.2);
    if(downloaded<2||!selected||video.paused)throw Error('handoff continuity');
    if(player.element!==audio||player.videoElement!==video||audio.paused||pauses||audio.currentTime<audioClock+0.4)
      throw Error('quality handoff disturbed independent audio');
    const completedDownloads=downloaded;
    await wait(150);if(downloaded!==completedDownloads)throw Error('quality handoff restaged');
    if(frames<4||maxGap>300)throw Error('handoff froze decoded output:'+maxGap);
    console.info('two-lane decoded quality handoff',256,128,'clock',clock,video.currentTime,'audio clock',audio.currentTime,'prefetched ranges',downloaded,'max frame gap',maxGap);
    const buffering=Object.getOwnPropertyDescriptor(Object.getPrototypeOf(player.visual),'buffering').get;
    let loading=true;
    Object.defineProperty(player.visual,'buffering',{get(){return loading||buffering.call(this);}});
    player.seek(5);
    await wait(300);player.play();
    if(!audio.paused||Math.abs(audio.currentTime-5)>0.02)throw Error('audio escaped delayed visual seek');
    loading=false;player.synchronizeVideo();
    await until(()=>!audio.paused&&!video.paused&&!audio.seeking&&!video.seeking&&!player.buffering);
    if(Math.abs(audio.currentTime-video.currentTime)>0.15)throw Error('seek lanes did not align');
    console.info('two-lane seek resumed together',audio.currentTime,video.currentTime);
  } finally {
    clearInterval(sync);video.cancelVideoFrameCallback(frameCallback);globalThis.fetch=nativeFetch;player.close();container.remove();
  }
}
