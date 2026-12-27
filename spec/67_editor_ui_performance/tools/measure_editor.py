#!/usr/bin/env python3
"""Measure the editor UI. Starts the editor per case, drives it over MCP and
prints the medians of get_performance_stats (about 8 s per case).

  GALLIUM_NOOP=true measure_editor.py --binary B --project P [--secs S] CASE...

CASE is scene[:opt,opt..], options:
  play            run the game (continuous frames)
  sel             select the first object
  reselect        edit mode, alternate the selection 10 times a second
  move            with sel: set_transform 10 times a second
  panels=a+b      show panels

"panels" is the average time per frame of panel refreshes (editor_panels).
GALLIUM_NOOP=true makes Mesa skip rasterization: without a GPU, ui_submit is
otherwise mostly llvmpipe drawing pixels. Leave it out for --shot.
Use a copy of the project: thumbnails the editor renders in that mode are
garbage (striped tiles in the Assets panel), and they are saved in resources/.
With a binary built from prototypes/, WISH_EDP=<mask> switches the changes on
and EDT=1 also prints how long the panel refreshes took.
--perf <perf binary> --perfout F records a profile (CG=1: with call graphs).
"""
import argparse,collections,json,os,statistics,subprocess,sys,tempfile,time,urllib.request
ap=argparse.ArgumentParser(); ap.add_argument('cases',nargs='+'); ap.add_argument('--binary',required=True); ap.add_argument('--project',required=True)
ap.add_argument('--port',type=int,default=8791); ap.add_argument('--secs',type=float,default=4); ap.add_argument('--out'); ap.add_argument('--shot'); ap.add_argument('--perf',help='perf binary'); ap.add_argument('--perfout')
a=ap.parse_args()
op=urllib.request.build_opener(urllib.request.ProxyHandler({}))
def rpc(m,p):
    r=urllib.request.Request('http://127.0.0.1:%d/mcp'%a.port,json.dumps({'jsonrpc':'2.0','id':1,'method':m,'params':p}).encode(),{'Content-Type':'application/json','Accept':'application/json, text/event-stream'})
    return json.loads(op.open(r,timeout=60).read())
def tool(n,**k):
    r=rpc('tools/call',{'name':n,'arguments':k})
    if 'result' not in r: raise SystemExit(str(r)[:400])
    c=r['result']['content'][0]
    if r['result'].get('isError'): print('  tool error',n,c.get('text','')[:200]); return {}
    try: return json.loads(c['text'])
    except Exception: return r['result']
def run(case):
    scene,_,o=case.partition(':'); o=[x for x in o.split(',') if x]
    err=tempfile.TemporaryFile('w+',errors='replace')
    env=dict(os.environ,SDL_VIDEODRIVER='offscreen',SDL_AUDIODRIVER='dummy')
    p=subprocess.Popen([a.binary,'--mode=editor','--project='+a.project,'--scene=scenes/%s.scene'%scene,'--renderer=sdl3_gl','--mute=true','--rebake=false','--mcp_port=%d'%a.port,'--max_fps=1000','--vsync=false','--width=1920','--height=1080'],env=env,stdout=subprocess.DEVNULL,stderr=err)
    try:
        t=time.time()
        while 1:
            try: rpc('initialize',{'protocolVersion':'2025-03-26','capabilities':{},'clientInfo':{'name':'m','version':'1'}}); break
            except OSError:
                if p.poll() is not None or time.time()-t>60: print(case,'no answer',p.poll()); return
                time.sleep(.2)
        time.sleep(2)
        ids=[]
        for x in o:
            if x.startswith('panels='):
                for n in x[7:].split('+'): tool('show_panel',panel=n); time.sleep(.2)
            if x.startswith('sel') or x=='reselect':
                h=tool('find_objects',limit=20) or {}
                def walk(v):
                    if isinstance(v,dict):
                        if 'id' in v and isinstance(v['id'],(int,str)): ids.append(v['id'])
                        for w in v.values(): walk(w)
                    elif isinstance(v,list):
                        for w in v: walk(w)
                walk(h)
                if ids: tool('select_objects',objects=[ids[0]])
        if 'play' in o: tool('set_play_state',state='play')
        time.sleep(1.5)
        tool('get_performance_stats',window=600)
        if a.perf:
            pr=subprocess.Popen([a.perf,'record','-F',os.environ.get('HZ','1500'),'-e','cpu-clock',*(['--call-graph','dwarf,16384'] if os.environ.get('CG') else []),'-o',a.perfout,'-p',str(p.pid),'--','sleep',str(a.secs)],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        t=time.time(); i=0
        while time.time()-t<a.secs:
            if 'reselect' in o and len(ids)>1: i+=1; tool('select_objects',objects=[ids[i%2]]); time.sleep(.1)
            elif 'move' in o: i+=1; tool('set_transform',object=ids[0],position=[i%7,0]); time.sleep(.1)
            else: time.sleep(.2)
        d=tool('get_performance_stats',window=600)
        if a.perf: pr.wait()
        if a.shot: 
            r=rpc('tools/call',{'name':'get_screenshot','arguments':{}})
            import base64
            for c in r['result']['content']:
                if c.get('type')=='image': open(a.shot,'wb').write(base64.b64decode(c['data']))
        f=d['frame']; w=f['work']['p50']; g=d['groups']; s=d['systems']
        ui=g['ui_editor']['p50'] if 'ui_editor' in g else 0
        print('%-34s work %6.2f  UI&editor %6.2f (%.0f%%)  widgets %6.2f p99 %.2f panel %.2f submit %.2f overlays %.2f thumbs %.2f other %.2f  panels %.2f n=%d uidraws=%s'%(case,w,ui,100*ui/max(w,1e-9),s['ui_widgets']['p50'],s['ui_widgets']['p99'],s['perf_panel']['p50'],s['ui_submit']['p50'],s['overlays']['p50'],s['thumbnails']['p50'],s['other']['p50'],d.get('background',{}).get('editor_panels',0),f['frames'],d['counters']['ui_draw_calls']['last']),flush=True)
        if a.out: os.makedirs(a.out,exist_ok=True); json.dump(d,open(os.path.join(a.out,case.replace(':','_').replace(',','_')+'.json'),'w'),indent=1)
    finally:
        p.terminate()
        try: p.wait(10)
        except Exception: p.kill()
    timers=collections.defaultdict(list)
    err.seek(0)
    for line in err:
        if line.startswith('EDT '): timers[line.split()[1]].append(float(line.split()[2]))
    for name,v in timers.items(): print('    refresh %-24s calls %3d  median %7.2f ms  max %7.2f ms'%(name,len(v),statistics.median(v),max(v)))
for c in a.cases: run(c)
