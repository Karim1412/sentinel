'use strict';
(() => {
  const $=id=>document.getElementById(id);
  const text=(id,value)=>{$(id).textContent=value;};
  const valid=v=>typeof v==='number'&&Number.isFinite(v);
  const number=(v,d=1)=>valid(v)?v.toFixed(d):'—';
  const title={UNKNOWN:'Measurement unavailable',MONITORING:'Monitoring',WARNING:'Warning',HIGH_WARNING:'High warning',URGENT:'Urgent warning',OVERFLOW:'Overflow threshold reached'};
  const messages={waiting_for_raqib:'Waiting for the first Raqib message.',raqib_stale:'Raqib readings are stale. Check its power and radio link.',markaz_disconnected:'Markaz is disconnected. Current values are unavailable.',
    water_units_required:'Confirm whether water_level is depth in cm or sensor distance.',mounting_datum_required:'Enter the sensor height above the chosen water-level zero.',invalid_water_measurement:'Raqib did not supply a valid water measurement.',
    overflow_threshold_required:'Enter the measured overflow height and warning thresholds.',collecting_history:'Collecting at least two minutes of water-level history.',unstable_trend:'The water-level trend is changing; no countdown is available.',
    falling_level:'Water is falling. There is no rising-water countdown.',no_sustained_rise:'Water is stable. There is no rising-water countdown.',beyond_30_minute_projection:'The projected crossing is beyond the 30-minute limit.',
    conditional_projection:'If the current rate of rise continues.',threshold_reached:'The measured level has reached the configured overflow height.',thresholds_required:'Set the four water-level warning thresholds.',
    measured_overflow_threshold:'The measured level has reached the configured overflow height.',level_or_conditional_eta:'Warning based on water height or a conditional overflow countdown.',
    water_level_threshold:'A configured water-level threshold has been reached.',below_warning_threshold:'Water is below the configured warning threshold.',held_until_confirmed_recovery:'Previous warning held until a sustained recovery is confirmed.',last_warning_unconfirmed:'Last warning retained. Current conditions cannot be confirmed.'};
  let latest=null, history=[], lastHistoryFetch=0;
  function render(s){
    latest=s;const p=s.data;const live=Boolean(s.live);document.body.classList.toggle('offline',!live);
    text('live',live?'Live readings':s.markaz_connected?'Markaz online · waiting':'Disconnected');$('live').className='pill'+(live?'':' muted');
    text('clock',s.server_time_utc?new Date(s.server_time_utc).toLocaleTimeString():'—');$('test-banner').hidden=!s.config?.test_mode;
    text('mqtt-state',s.mqtt_connected?'MQTT connected':'MQTT disconnected');$('mqtt-dot').className='dot'+(s.mqtt_connected?' on':'');
    text('markaz-state',s.markaz_connected?'Brain online':'Disconnected');text('raqib-state',live?'Measurements received':'No current reading');
    text('gateway-check',s.last_rejection||(!s.mqtt_connected?'Broker disconnected':s.markaz_connected?'Receiving Markaz results':'Waiting for Markaz'));
    text('source-age',valid(s.source_age_seconds)?`Source age ${s.source_age_seconds.toFixed(1)} s`:'No source reading');
    const a=p?.alert||{status:'UNKNOWN',held:false};const status=title[a.status]?a.status:'UNKNOWN';
    $('alert-panel').className='alert-panel '+status.toLowerCase();text('alert-title',(a.held?'Held · ':'')+title[status]);text('alert-badge',status.replaceAll('_',' '));
    text('alert-detail',messages[a.reason]||(!p?'Start the gateway and connect Markaz to MQTT.':'Waiting for valid measurements.'));
    const w=live?p?.water:null,r=live?p?.rain:null;
    text('level',number(w?.level_cm));text('level-note',valid(p?.raw?.water_level)?`Ultrasonic distance: ${number(p.raw.water_level)} cm${p.raw.water_level<=50?' — BARRIER DOWN':' — barrier up'}`:valid(w?.freeboard_cm)?`${number(w.freeboard_cm)} cm below overflow`:messages[p?.water?.status]||'Waiting for a measurement');
    $('level-meter').style.width=valid(w?.level_cm)&&valid(w?.overflow_cm)&&w.overflow_cm>0?`${Math.max(0,Math.min(100,w.level_cm/w.overflow_cm*100))}%`:'0%';
    text('eta',number(w?.eta_minutes));text('eta-note',messages[p?.water?.status]||'Needs a consistent water-level trend');
    text('trend-summary',valid(w?.rise_cm_per_min)?`${number(w.rise_cm_per_min,2)} cm/min · ${w.history_points} trend points`:'Only received measurements are recorded');
    text('rain-state',r?.plate_state==='wet_like'?'Plate wet':r?.plate_state==='dry_like'?'Plate dry':'Unknown');
    text('rain-note',valid(r?.wetness_index)?`Relative plate wetness ${number(r.wetness_index,0)}/100`:'Rain-plate reference or fresh reading required');
    const activity={low:'Low activity',elevated:'Elevated activity',strong:'Strong activity',dry_plate:'Plate dry'};
    text('sound-state',activity[r?.activity]||'Unavailable');text('sound-note',valid(r?.sound_activity_index)?`Relative sound index ${number(r.sound_activity_index,0)}/100`:'Confirm sound scale and reference values');
    const h=p?.haris;const ack=Boolean(h?.receipt_confirmed&&s.markaz_connected);
    text('haris-state',!h?.enabled?'Transmission disabled':h.status==='waiting_for_haris_hello'?'Waiting for Harris hello':ack?'Receipt acknowledged':'Receipt pending');
    text('sent-status',h?.sent_sequence?title[h.last_sent_status]||h.last_sent_status:'—');text('receipt',ack?'Acknowledged':h?.enabled?'Awaiting acknowledgement':'Disabled');
    text('display',ack&&h.display_confirmed===true?'Confirmed':'Not confirmed');text('voice',ack&&h.voice_confirmed===true?'Confirmed':'Not confirmed');
    text('tx-wait',s.markaz_connected&&h?.enabled?`${number(h.tx_wait_seconds,0)} s`:'—');
    const unitNames={unknown:'Unit not confirmed',adc:'Raw ADC (0–4095)',percent:'Relative percentage; not VWC',depth_cm:'Water depth (cm)',distance_cm:'Sensor-to-water distance (cm)',dbfs:'Digital RMS (dBFS)',index:'Relative index (0–100)'};
    for(const key of ['humidity','raindrop','water_level','rain_sound']){text('raw-'+key,live?number(p?.raw?.[key],2):'—');text('unit-'+key,unitNames[p?.units?.[key]]||'Unit not confirmed');}
    text('integrity',p?.link?.integrity==='sequence_checked_unauthenticated'?'Sequence checked':'Legacy JSON · no sequence');
    text('accepted',p?.link?.accepted??0);text('rejected',p?.link?.rejected??0);text('rssi',live&&valid(p?.link?.rssi_dbm)?`${number(p.link.rssi_dbm,0)} dBm`:'—');
    const c=s.config||{};text('setup-note',!c.radio_confirmed&&!c.test_mode?'LoRa is disabled until the teammate’s settings are confirmed.':c.water_unit==='unknown'?'Raw reception works; confirm water units to enable level interpretation.':!valid(c.overflow_cm)?'Set the overflow height and warning thresholds to enable alerts.':'The soil value is a sensor reading, not VWC. Rain sound is an uncalibrated activity indicator.');
    drawHistory(history,c);
  }
  function drawHistory(rows,c={}){
    const svg=$('chart');svg.replaceChildren();const NS='http://www.w3.org/2000/svg';
    function add(tag,attrs,content){const e=document.createElementNS(NS,tag);for(const [k,v]of Object.entries(attrs))e.setAttribute(k,String(v));if(content!==undefined)e.textContent=content;svg.appendChild(e);return e;}
    const good=rows.filter(r=>valid(r.level_cm)&&Number.isFinite(Date.parse(r.at_utc)));$('chart-empty').hidden=good.length>0;text('history-count',`${rows.length} readings`);
    if(!good.length)return;
    const start=Date.parse(rows[0].at_utc),end=Math.max(start+1000,Date.parse(rows.at(-1).at_utc));
    const max=Math.max(1,...good.map(r=>r.level_cm),valid(c.overflow_cm)?c.overflow_cm:0)*1.12;
    const x=t=>48+(t-start)/(end-start)*692,y=v=>210-v/max*185;
    for(let i=0;i<5;i++){const v=max*i/4;add('line',{x1:48,x2:740,y1:y(v),y2:y(v),class:'chart-grid'});add('text',{x:38,y:y(v)+4,'text-anchor':'end',class:'chart-label'},v.toFixed(0));}
    if(valid(c.overflow_cm))add('line',{x1:48,x2:740,y1:y(c.overflow_cm),y2:y(c.overflow_cm),class:'threshold'});
    let path='',prev=null;for(const r of rows){const t=Date.parse(r.at_utc);if(!valid(r.level_cm)||!Number.isFinite(t)){prev=null;continue;}
      const join=prev!==null&&t-prev<=1000*(c.stale_seconds||90);path+=`${join?'L':'M'}${x(t).toFixed(1)},${y(r.level_cm).toFixed(1)} `;prev=t;
      add('circle',{cx:x(t),cy:y(r.level_cm),r:2,class:'chart-point'});
    }add('path',{d:path,class:'chart-line'});
    for(const [t,pos,anchor]of [[start,48,'start'],[end,740,'end']])add('text',{x:pos,y:232,'text-anchor':anchor,class:'chart-label'},new Date(t).toLocaleTimeString());
  }
  function disconnected(){
    const s=latest?structuredClone(latest):{data:null,config:{}};s.live=false;s.markaz_connected=false;s.mqtt_connected=false;s.last_rejection='Gateway unavailable';
    if(s.data){s.data.alert.fresh=false;s.data.alert.held=['WARNING','HIGH_WARNING','URGENT','OVERFLOW'].includes(s.data.alert.status);if(!s.data.alert.held)s.data.alert.status='UNKNOWN';s.data.alert.reason=s.data.alert.held?'last_warning_unconfirmed':'markaz_disconnected';s.data.water.status='markaz_disconnected';}
    render(s);
  }
  async function poll(){
    try{const r=await fetch('/api/status',{cache:'no-store',signal:AbortSignal.timeout(3000)});if(!r.ok)throw Error('status');const s=await r.json();render(s);
      if(Date.now()-lastHistoryFetch>5000){const h=await fetch('/api/history',{cache:'no-store',signal:AbortSignal.timeout(3000)});if(h.ok){history=await h.json();lastHistoryFetch=Date.now();drawHistory(history,s.config);}}
    }catch(e){disconnected();}finally{setTimeout(poll,1000);}
  }
  window.OuedUI={render,drawHistory,disconnected};if(!window.__OUED_TEST__)poll();
})();
