// DOM behaviour checks; not a full browser rendering or hardware test.
const assert=require('node:assert/strict');
const fs=require('node:fs');const path=require('node:path');const {JSDOM}=require('jsdom');
const root=path.resolve(__dirname,'..');
const dom=new JSDOM(fs.readFileSync(path.join(root,'dashboard/index.html'),'utf8'),{runScripts:'outside-only',url:'http://localhost:8765'});
const w=dom.window;w.__OUED_TEST__=true;w.structuredClone=structuredClone;
w.eval(fs.readFileSync(path.join(root,'dashboard/app.js'),'utf8'));
const get=id=>w.document.getElementById(id).textContent;
const s={live:true,markaz_connected:true,mqtt_connected:true,server_time_utc:'2026-12-09T00:00:00Z',source_age_seconds:1,
 config:{water_unit:'depth_cm',radio_confirmed:true,overflow_cm:50,stale_seconds:90},data:{
  raw:{humidity:65,raindrop:50,water_level:32.5,rain_sound:72},units:{humidity:'percent',raindrop:'percent',water_level:'depth_cm',rain_sound:'index'},
  alert:{status:'URGENT',observed_status:'URGENT',fresh:true,held:false,reason:'level_or_conditional_eta'},
  water:{level_cm:32.5,freeboard_cm:17.5,overflow_cm:50,rise_cm_per_min:10,eta_minutes:1.75,status:'conditional_projection',history_points:7},
  rain:{plate_state:'wet_like',wetness_index:50,sound_activity_index:77.5,activity:'strong'},
  link:{accepted:7,rejected:0,integrity:'legacy_json_unverified',rssi_dbm:-64},
  haris:{enabled:true,sent_sequence:1,acknowledged_sequence:1,last_sent_status:'URGENT',receipt_confirmed:true,display_confirmed:false,voice_confirmed:false,tx_wait_seconds:4}}};
w.OuedUI.render(s);assert.equal(get('level'),'32.5');assert.equal(get('eta'),'1.8');assert.equal(get('rain-state'),'Plate wet');
assert.equal(get('sound-state'),'Strong activity');assert.equal(get('receipt'),'Acknowledged');assert.equal(get('voice'),'Not confirmed');
w.OuedUI.disconnected();assert.equal(get('level'),'—');assert.equal(get('eta'),'—');assert.equal(get('raw-water_level'),'—');
assert.match(get('alert-title'),/Held/);assert.equal(get('receipt'),'Awaiting acknowledgement');
const t=structuredClone(s);t.config.test_mode=true;w.OuedUI.render(t);assert.equal(w.document.getElementById('test-banner').hidden,false);
w.OuedUI.drawHistory([{at_utc:'2026-12-09T00:00:00Z',level_cm:10},{at_utc:'2026-12-09T00:00:30Z',level_cm:12},{at_utc:'2026-12-09T00:03:00Z',level_cm:13}],s.config);
const plot=w.document.querySelector('.chart-line').getAttribute('d');assert.equal((plot.match(/M/g)||[]).length,2);
const clean=structuredClone(s);clean.live=false;clean.data.alert.status='UNKNOWN';clean.data.water.eta_minutes=null;clean.data.rain.sound_activity_index=null;
w.OuedUI.render(clean);assert.equal(get('level'),'—');assert.equal(get('rain-state'),'Unknown');
console.log('Dashboard DOM: live, stale, held warning, receipt vs playback, test banner and chart gaps PASS');
