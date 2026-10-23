# Item atlas coverage visualizer + items.json display editor.
#
#   py item_atlas_editor.py        starts http://127.0.0.1:8078 and opens it
#
# Shows each item atlas (ground / pack / equip) as a tab: every baked frame is drawn in a grid,
# GREEN-bordered when some display in items.json references it, RED when it is an ORPHAN (no display
# uses it). Click a frame to inspect it (zoomed, with its source pak/sprite/frame) and see which
# displays reference it. The right panel lists every display and lets you add / remove / edit entries
# (model + per-sex ground/pack/equip frames) and assign the currently selected frame into a view, then
# Save writes the catalog back to stage/client/data/items.json.
#
# NOTE: items.json is normally GENERATED (generate_item_recipes.ps1 -> dedup). Edits made here are
# DIRECT and a regeneration would overwrite them - treat this as hand-curation of the display catalog,
# or fold the additions back into the item table / overrides if you keep regenerating.
#
# Reads  : stage/client/sprites/item_atlases.pak, stage/client/data/items.json,
#          working/reference/historical/projects/assetc/recipes/item_atlases.json (for per-frame source provenance)
# Writes : stage/client/data/items.json (displays array; notes preserved)

import json
import struct
import http.server
import webbrowser
from pathlib import Path

repo = Path(__file__).resolve().parents[3]
atlas_pak = repo / "assets" / "client" / "sprites" / "item_atlases.pak"
items_path = repo / "assets" / "client" / "data" / "items.json"
recipe_path = repo / "projects" / "tools" / "assetc" / "recipes" / "item_atlases.json"
port = 8078

FILE_HDR = 20
SPR_HDR = 100
ENTRY = 8
FRAME = 12
POSTPAD = 4
SPRITE_NAMES = ["ground", "pack", "equip"]


def parse_atlas():
    d = atlas_pak.read_bytes()
    n = struct.unpack_from("<I", d, FILE_HDR)[0]
    sprites = []
    for i in range(n):
        off, size = struct.unpack_from("<II", d, FILE_HDR + 4 + i * ENTRY)
        fc = struct.unpack_from("<I", d, off + SPR_HDR)[0]
        frames = [list(struct.unpack_from("<HHHH", d, off + SPR_HDR + 4 + j * FRAME)) for j in range(fc)]
        png = d[off + SPR_HDR + 4 + fc * FRAME + POSTPAD: off + size]
        sprites.append({"frames": frames, "png": png})
    return sprites


def source_maps():
    recipe = json.loads(recipe_path.read_text(encoding="utf-8-sig"))
    maps = []
    for sp in recipe["sprites"]:
        m = []
        for blk in sp["frames"]:
            pak = Path(blk["source_pak"]).stem
            for f in range(blk["first"], blk["last"] + 1):
                m.append([pak, blk["sprite"], f])
        maps.append(m)
    return maps


def load_items():
    return json.loads(items_path.read_text(encoding="utf-8-sig"))


class handler(http.server.BaseHTTPRequestHandler):
    def _send(self, body, ctype):
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/":
            self._send(PAGE.encode("utf-8"), "text/html; charset=utf-8")
            return
        if self.path == "/data":
            sprites = parse_atlas()
            smaps = source_maps()
            doc = load_items()
            payload = {
                "sprites": [
                    {
                        "name": SPRITE_NAMES[i] if i < len(SPRITE_NAMES) else "sprite%d" % i,
                        "frames": sprites[i]["frames"],
                        "sources": smaps[i] if i < len(smaps) else [],
                    }
                    for i in range(len(sprites))
                ],
                "displays": doc.get("displays", []),
            }
            self._send(json.dumps(payload).encode("utf-8"), "application/json")
            return
        if self.path.startswith("/sheet/"):
            idx = int(self.path.rsplit("/", 1)[1])
            self._send(parse_atlas()[idx]["png"], "image/png")
            return
        self.send_response(404)
        self.end_headers()

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        if self.path == "/save":
            incoming = json.loads(body)
            doc = load_items()
            doc["displays"] = incoming["displays"]
            items_path.write_text(json.dumps(doc, indent="\t") + "\n", encoding="utf-8", newline="\n")
            self._send(b"ok", "text/plain")
            return
        self.send_response(404)
        self.end_headers()

    def log_message(self, *a):
        pass


PAGE = r'''<!DOCTYPE html>
<html><head><meta charset="utf-8"><title>Item Atlas Editor</title>
<style>
  body{font-family:Segoe UI,sans-serif;margin:0;background:#1e1e24;color:#dcdce2;display:flex;flex-direction:column;height:100vh;overflow:hidden}
  #top{padding:8px 12px;background:#2a2a33;display:flex;align-items:center;gap:14px;border-bottom:1px solid #444}
  #help{padding:6px 12px;background:#202028;border-bottom:1px solid #3a3a44;font-size:12px;color:#bcc}
  .sw{display:inline-block;width:10px;height:10px;border-radius:2px;vertical-align:middle;margin-right:3px}
  #tabs{display:flex;gap:4px}
  .tab{padding:6px 16px;background:#3a3a44;border-radius:6px 6px 0 0;cursor:pointer;font-size:14px}
  .tab.active{background:#3a7a4a;color:#fff}
  #cov{font-size:13px;color:#cbe;min-width:178px}
  #status{width:150px;text-align:right;overflow:hidden;white-space:nowrap}
  button{background:#4466cc;color:#fff;border:none;padding:6px 12px;border-radius:5px;cursor:pointer;font-size:13px}
  button:hover{filter:brightness(1.15)}
  button.warn{background:#aa4444}
  #main{display:flex;flex:1;min-height:0}
  #grid{flex:1;overflow:auto;padding:10px;display:flex;flex-wrap:wrap;align-content:flex-start;gap:6px}
  .cell{width:58px;text-align:center;cursor:pointer;border:2px solid #444;border-radius:4px;padding:2px;background:#26262e}
  .cell.matched{border-color:#54c454}
  .cell.orphan{border-color:#e05555}
  .cell.sel{outline:3px solid #ffcc44;outline-offset:1px}
  .cell canvas{background:#15151a;display:block;margin:0 auto;image-rendering:pixelated}
  .cell .idx{font-size:10px;color:#9aa}
  #side{width:470px;background:#24242c;overflow:auto;padding:12px;border-left:1px solid #444}
  input,select{background:#33333c;color:#eee;border:1px solid #555;border-radius:4px;padding:3px 6px;font-size:13px}
  .disprow{padding:4px 6px;border-radius:4px;cursor:pointer;font-size:13px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
  .disprow:hover{background:#33333c}
  .disprow.sel{background:#3a4a6a}
  .field{margin:5px 0;display:flex;align-items:center;gap:6px;font-size:13px}
  .field label{width:96px;color:#bbb}
  .small{font-size:12px;color:#9aa}
  h3{margin:12px 0 4px;font-size:15px;color:#cde}
  #displaylist{max-height:230px;overflow:auto;border:1px solid #3a3a44;border-radius:5px;margin:6px 0}
  hr{border:none;border-top:1px solid #3a3a44;margin:10px 0}
  .pill{display:inline-block;background:#333;border-radius:10px;padding:1px 8px;font-size:11px;margin:2px 2px 0 0}
</style></head>
<body>
<div id="top">
  <strong>Item Atlas Editor</strong>
  <div id="tabs"></div>
  <div id="cov"></div>
  <label class="small"><input type="checkbox" id="onlyorphan"> only orphans</label>
  <span style="flex:1"></span>
  <span id="status" class="small"></span>
  <button id="save">Save items.json</button>
</div>
<div id="help">
  Each atlas frame should belong to an <b>entry</b> in items.json (one item's look).
  <span class="sw" style="background:#54c454"></span>assigned
  &nbsp;<span class="sw" style="background:#e05555"></span>orphan (no entry yet).
  Click a frame to inspect/assign it; edit or add entries on the right, then Save.
</div>
<div id="main">
  <div id="grid"></div>
  <div id="side">
    <div id="inspector" class="small">Click a frame on the left to inspect or assign it.</div>
    <hr>
    <h3 style="margin-top:0">Entries (<span id="entcount">0</span>)</h3>
    <div class="small" style="margin-bottom:6px">An <b>entry</b> = one item look: a <b>model</b> pak (or none, for icon-only items like potions/rings) plus male/female ground+pack+equip frames. This is NOT a pak list - the paks already exist; an entry just names one in its model field.</div>
    <div style="display:flex;gap:6px;align-items:center">
      <button id="adddisp" title="creates a new empty entry in items.json (not a pak)">+ New blank entry</button>
      <input id="filter" placeholder="search entries by model or id" style="flex:1">
    </div>
    <div id="displaylist"></div>
    <div id="editform"></div>
  </div>
</div>
<script>
let DATA=null, sheets=[], active=0, selFrame=null, selDisplay=null, dirty=false, draft=null;
const ROLE=['ground_frame','pack_frame','equip_frame'];
const unisexUI=new Map();

async function load(){
  DATA = await (await fetch('/data')).json();
  sheets = DATA.sprites.map((s,i)=>{const img=new Image();img.src='/sheet/'+i;return img;});
  await Promise.all(sheets.map(img=>new Promise(r=>{img.complete?r():(img.onload=r,img.onerror=r);})));
  renderTabs(); renderGrid(); renderInspector(); renderList(); renderForm();
}

function refSet(s){
  const role=ROLE[s], set=new Set();
  for(const d of DATA.displays) for(const sex of ['male','female']){const v=d[sex]; if(v && v[role]!=null) set.add(v[role]);}
  return set;
}
function ensureView(d,sex){ if(!d[sex]) d[sex]={ground_frame:null,pack_frame:null,equip_frame:null}; }
function newDisplay(){ const id=DATA.displays.reduce((m,d)=>Math.max(m,d.display_id||0),0)+1; const nd={display_id:id,model:null,male:null,female:null}; DATA.displays.push(nd); return nd; }
function draftIsBare(d){ if(d.model) return false; const m=d.male||{}, f=d.female||{}; let c=0; for(const k of ['ground_frame','pack_frame','equip_frame']){ if(m[k]!=null) c++; if(f[k]!=null && f[k]!==m[k]) c++; } return c<=1; }
function dropDraftIfBare(){ if(draft && draftIsBare(draft)){ DATA.displays=DATA.displays.filter(x=>x!==draft); if(selDisplay===draft) selDisplay=null; draft=null; } }
function clickFrame(i){
  const refs=frameRefs(active,i), role=ROLE[active];
  if(refs.length){ dropDraftIfBare(); selDisplay=refs[0].d; }                       // matched -> open its entry
  else if(selDisplay){ if(unisexOn(selDisplay)){ ensureView(selDisplay,'male'); ensureView(selDisplay,'female'); selDisplay.male[role]=i; selDisplay.female[role]=i; dirty=true; } } // orphan + open entry -> add
  else { dropDraftIfBare(); const nd=newDisplay(); ensureView(nd,'male'); ensureView(nd,'female'); nd.male[role]=i; nd.female[role]=i; unisexUI.set(nd,true); draft=nd; selDisplay=nd; } // orphan + nothing open -> new draft
  selFrame={s:active,i:i};
  renderGrid(); renderInspector(); renderList(); renderForm();
}
function frameRefs(s,i){ const role=ROLE[s], out=[]; for(const d of DATA.displays) for(const sex of ['male','female']){const v=d[sex]; if(v && v[role]===i) out.push({d,sex});} return out; }
function viewEqual(a,b){ if(!a||!b) return false; return a.ground_frame===b.ground_frame && a.pack_frame===b.pack_frame && a.equip_frame===b.equip_frame; }
function unisexOn(d){ return unisexUI.has(d) ? unisexUI.get(d) : viewEqual(d.male,d.female); }

function renderTabs(){
  const t=document.getElementById('tabs'); t.innerHTML='';
  DATA.sprites.forEach((s,i)=>{const el=document.createElement('div'); el.className='tab'+(i===active?' active':''); el.textContent=s.name; el.onclick=()=>{active=i;selFrame=null;renderTabs();renderGrid();renderInspector();}; t.appendChild(el);});
}

function renderGrid(){
  const sp=DATA.sprites[active], ref=refSet(active), total=sp.frames.length;
  document.getElementById('cov').textContent = sp.name+': '+ref.size+'/'+total+' matched, '+(total-ref.size)+' orphan';
  const g=document.getElementById('grid'); g.innerHTML='';
  const onlyOrphan=document.getElementById('onlyorphan').checked, img=sheets[active];
  for(let i=0;i<total;i++){
    const isRef=ref.has(i); if(onlyOrphan && isRef) continue;
    const f=sp.frames[i], w=f[2], h=f[3];
    const cell=document.createElement('div');
    cell.className='cell '+(isRef?'matched':'orphan')+((selFrame&&selFrame.s===active&&selFrame.i===i)?' sel':'');
    const sc=Math.max(1,Math.min(4,Math.floor(46/Math.max(w,h,1))));
    const cv=document.createElement('canvas'); cv.width=Math.max(1,w*sc); cv.height=Math.max(1,h*sc);
    const ctx=cv.getContext('2d'); ctx.imageSmoothingEnabled=false; if(w&&h) ctx.drawImage(img,f[0],f[1],w,h,0,0,w*sc,h*sc);
    cell.appendChild(cv);
    const idx=document.createElement('div'); idx.className='idx'; idx.textContent=i; cell.appendChild(idx);
    cell.onclick=()=>clickFrame(i);
    g.appendChild(cell);
  }
}

function renderInspector(){
  const box=document.getElementById('inspector');
  if(!selFrame){box.innerHTML='Click a frame to inspect it.';return;}
  const sp=DATA.sprites[selFrame.s], f=sp.frames[selFrame.i], w=f[2], h=f[3];
  box.innerHTML='';
  const h3=document.createElement('h3'); h3.textContent=sp.name+' frame '+selFrame.i; box.appendChild(h3);
  const sc=Math.max(1,Math.min(8,Math.floor(110/Math.max(w,h,1))));
  const cv=document.createElement('canvas'); cv.width=Math.max(1,w*sc); cv.height=Math.max(1,h*sc);
  cv.style.background='#15151a'; cv.style.imageRendering='pixelated';
  const ctx=cv.getContext('2d'); ctx.imageSmoothingEnabled=false; if(w&&h) ctx.drawImage(sheets[selFrame.s],f[0],f[1],w,h,0,0,w*sc,h*sc);
  box.appendChild(cv);
  const src=(sp.sources&&sp.sources[selFrame.i])||null;
  const meta=document.createElement('div'); meta.className='small';
  meta.innerHTML=(src?'source: <b>'+src[0]+'</b> sprite '+src[1]+' frame '+src[2]+'<br>':'')+'size '+w+'x'+h;
  box.appendChild(meta);
  const refs=frameRefs(selFrame.s,selFrame.i);
  const info=document.createElement('div'); info.className='small'; info.style.margin='6px 0';
  info.innerHTML = refs.length
    ? 'Assigned to: '+refs.map(r=>'<span class="pill">entry #'+r.d.display_id+' '+(r.d.model||'(icon)')+' / '+r.sex+'</span>').join('')
    : '<b style="color:#e05555">ORPHAN</b> - not used by any entry yet.';
  box.appendChild(info);
  const act=document.createElement('div'); const role=ROLE[selFrame.s];
  if(selDisplay && !unisexOn(selDisplay)){
    ['male','female'].forEach(sex=>{
      const b=document.createElement('button'); b.style.marginRight='4px'; b.style.marginBottom='4px';
      b.textContent='Assign to entry #'+selDisplay.display_id+' ('+sex+' '+sp.name+')';
      b.onclick=()=>{ensureView(selDisplay,sex); selDisplay[sex][role]=selFrame.i; dirty=true; renderGrid(); renderInspector(); renderForm();};
      act.appendChild(b);
    });
  }
  box.appendChild(act);
  const hint=document.createElement('div'); hint.className='small'; hint.style.marginTop='6px';
  if(refs.length) hint.textContent='Opened entry #'+refs[0].d.display_id+' on the right for editing.';
  else if(selDisplay && unisexOn(selDisplay)) hint.textContent='Clicking frames adds them to entry #'+selDisplay.display_id+'. Click Done to finish.';
  else if(selDisplay) hint.textContent='Assign with the male/female buttons in entry #'+selDisplay.display_id+'.';
  else hint.textContent='Orphan - a new entry was started on the right.';
  box.appendChild(hint);
}

function renderList(){
  const lw=document.getElementById('displaylist'); lw.innerHTML='';
  const ec=document.getElementById('entcount'); if(ec) ec.textContent=DATA.displays.length;
  const f=(document.getElementById('filter').value||'').toLowerCase().trim();
  for(const d of DATA.displays){
    if(f && !((d.model||'').toLowerCase().includes(f) || String(d.display_id)===f)) continue;
    const row=document.createElement('div'); row.className='disprow'+(selDisplay===d?' sel':'');
    row.textContent='#'+d.display_id+'  '+(d.model||'(icon-only)');
    row.onclick=()=>{ dropDraftIfBare(); selDisplay=d; renderList(); renderForm(); renderInspector(); };
    lw.appendChild(row);
  }
}

function drawThumb(cv,roleSprite,frameIdx,size){
  const sp=DATA.sprites[roleSprite];
  if(frameIdx==null||frameIdx<0||frameIdx>=sp.frames.length){cv.width=size;cv.height=size;cv.getContext('2d').clearRect(0,0,size,size);cv.title='(none)';return;}
  const f=sp.frames[frameIdx], w=f[2], h=f[3];
  const sc=Math.max(1,Math.min(6,Math.floor((size-2)/Math.max(w,h,1))));
  cv.width=Math.max(1,w*sc); cv.height=Math.max(1,h*sc); cv.title=sp.name+' '+frameIdx;
  const ctx=cv.getContext('2d'); ctx.imageSmoothingEnabled=false; if(w&&h) ctx.drawImage(sheets[roleSprite],f[0],f[1],w,h,0,0,w*sc,h*sc);
}
function viewPanel(d,sex){
  const panel=document.createElement('div'); panel.style.cssText='flex:1;min-width:0;background:#26262e;border:1px solid #3a3a44;border-radius:6px;padding:8px';
  const head=document.createElement('div'); head.className='field';
  const cb=document.createElement('input'); cb.type='checkbox'; cb.checked=!!d[sex];
  cb.onchange=()=>{cb.checked?ensureView(d,sex):(d[sex]=null); dirty=true; renderForm(); renderGrid(); renderInspector();};
  head.appendChild(cb);
  const t=document.createElement('strong'); t.textContent=(sex==='male'?'Male':'Female'); head.appendChild(t);
  panel.appendChild(head);
  if(!d[sex]){const n=document.createElement('div'); n.className='small'; n.textContent='(no '+sex+' view - check to add)'; panel.appendChild(n); return panel;}
  [['ground',0,'ground_frame'],['pack',1,'pack_frame'],['equip',2,'equip_frame']].forEach(triple=>{
    const label=triple[0], rs=triple[1], key=triple[2];
    const row=document.createElement('div'); row.style.cssText='display:flex;align-items:center;gap:8px;margin:6px 0';
    const cv=document.createElement('canvas'); cv.style.cssText='background:#15151a;image-rendering:pixelated;min-width:20px'; drawThumb(cv,rs,d[sex][key],52);
    row.appendChild(cv);
    const col=document.createElement('div');
    const lab=document.createElement('div'); lab.className='small'; lab.textContent=label; col.appendChild(lab);
    const inp=document.createElement('input'); inp.type='number'; inp.style.width='64px'; inp.value=(d[sex][key]==null?'':d[sex][key]);
    inp.oninput=()=>{const v=inp.value.trim(); d[sex][key]=(v===''?null:parseInt(v)); dirty=true; drawThumb(cv,rs,d[sex][key],52); renderGrid(); renderInspector();};
    col.appendChild(inp);
    if(selFrame && selFrame.s===rs){
      const b=document.createElement('button'); b.textContent='use '+selFrame.i; b.style.cssText='margin-left:6px;padding:2px 7px;font-size:12px';
      b.onclick=()=>{d[sex][key]=selFrame.i; inp.value=selFrame.i; dirty=true; drawThumb(cv,rs,d[sex][key],52); renderGrid(); renderInspector();};
      col.appendChild(b);
    }
    row.appendChild(col); panel.appendChild(row);
  });
  return panel;
}
function combinedPanel(d){
  ensureView(d,'male'); ensureView(d,'female');
  const panel=document.createElement('div'); panel.style.cssText='background:#26262e;border:1px solid #3a3a44;border-radius:6px;padding:8px;margin-top:8px';
  const head=document.createElement('div'); head.innerHTML='<strong>Both genders (unisex)</strong> <span class="small">- written to male + female</span>'; panel.appendChild(head);
  [['ground',0,'ground_frame'],['pack',1,'pack_frame'],['equip',2,'equip_frame']].forEach(triple=>{
    const label=triple[0], rs=triple[1], key=triple[2];
    const row=document.createElement('div'); row.style.cssText='display:flex;align-items:center;gap:8px;margin:6px 0';
    const cv=document.createElement('canvas'); cv.style.cssText='background:#15151a;image-rendering:pixelated;min-width:20px'; drawThumb(cv,rs,d.male[key],52);
    row.appendChild(cv);
    const col=document.createElement('div');
    const lab=document.createElement('div'); lab.className='small'; lab.textContent=label+(key==='equip_frame'?' (leave empty - not equipable)':''); col.appendChild(lab);
    const inp=document.createElement('input'); inp.type='number'; inp.style.width='64px'; inp.value=(d.male[key]==null?'':d.male[key]);
    inp.oninput=()=>{const v=inp.value.trim(); const nv=(v===''?null:parseInt(v)); d.male[key]=nv; d.female[key]=nv; dirty=true; drawThumb(cv,rs,nv,52); renderGrid(); renderInspector();};
    col.appendChild(inp);
    if(selFrame && selFrame.s===rs){
      const b=document.createElement('button'); b.textContent='use '+selFrame.i; b.style.cssText='margin-left:6px;padding:2px 7px;font-size:12px';
      b.onclick=()=>{d.male[key]=selFrame.i; d.female[key]=selFrame.i; inp.value=selFrame.i; dirty=true; drawThumb(cv,rs,selFrame.i,52); renderGrid(); renderInspector();};
      col.appendChild(b);
    }
    row.appendChild(col); panel.appendChild(row);
  });
  return panel;
}

function renderForm(){
  const fw=document.getElementById('editform'); fw.innerHTML='';
  if(!selDisplay) return;
  const d=selDisplay;
  const h=document.createElement('h3'); h.textContent='Editing entry #'+d.display_id; fw.appendChild(h);
  const mf=document.createElement('div'); mf.className='field';
  const ml=document.createElement('label'); ml.textContent='model pak'; mf.appendChild(ml);
  const mi=document.createElement('input'); mi.value=d.model||''; mi.placeholder='pak name, or empty for icon-only'; mi.style.flex='1';
  mi.oninput=()=>{d.model=mi.value.trim()||null; dirty=true; renderList();};
  mf.appendChild(mi); fw.appendChild(mf);
  const uni=document.createElement('div'); uni.className='field'; uni.style.marginTop='8px';
  const ucb=document.createElement('input'); ucb.type='checkbox'; ucb.checked=unisexOn(d);
  ucb.onchange=()=>{ unisexUI.set(d,ucb.checked); if(ucb.checked){ ensureView(d,'male'); d.female={ground_frame:d.male.ground_frame,pack_frame:d.male.pack_frame,equip_frame:d.male.equip_frame}; } dirty=true; renderForm(); renderGrid(); renderInspector(); };
  uni.appendChild(ucb);
  const ul=document.createElement('span'); ul.innerHTML='<b>Same for both genders</b> (unisex / icon-only)'; uni.appendChild(ul);
  fw.appendChild(uni);
  if(unisexOn(d)){
    fw.appendChild(combinedPanel(d));
  } else {
    const panels=document.createElement('div'); panels.style.cssText='display:flex;gap:8px;margin-top:8px';
    panels.appendChild(viewPanel(d,'male'));
    panels.appendChild(viewPanel(d,'female'));
    fw.appendChild(panels);
  }
  const done=document.createElement('button'); done.textContent='Done'; done.style.marginTop='8px'; done.style.marginRight='6px';
  done.onclick=()=>{ dropDraftIfBare(); selDisplay=null; renderForm(); renderList(); renderGrid(); renderInspector(); };
  fw.appendChild(done);
  const rb=document.createElement('button'); rb.className='warn'; rb.style.marginTop='8px'; rb.textContent='Remove entry #'+d.display_id;
  rb.onclick=()=>{DATA.displays=DATA.displays.filter(x=>x!==d); selDisplay=null; dirty=true; renderList(); renderForm(); renderGrid(); renderInspector();};
  fw.appendChild(rb);
}

document.getElementById('onlyorphan').onchange=renderGrid;
document.getElementById('filter').oninput=renderList;
document.getElementById('adddisp').onclick=()=>{selDisplay=newDisplay(); dirty=true; renderList(); renderForm();};
document.getElementById('save').onclick=async()=>{
  const r=await fetch('/save',{method:'POST',body:JSON.stringify({displays:DATA.displays})});
  document.getElementById('status').textContent=r.ok?'saved '+DATA.displays.length+' entries':'save failed';
  if(r.ok) dirty=false;
};
window.onbeforeunload=()=>dirty?'Unsaved changes':undefined;
load();
</script>
</body></html>'''


def main():
    url = "http://127.0.0.1:%d" % port
    print("item atlas editor: %s  (Ctrl+C to stop)" % url)
    webbrowser.open(url)
    http.server.ThreadingHTTPServer(("127.0.0.1", port), handler).serve_forever()


if __name__ == "__main__":
    main()
