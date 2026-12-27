"""Writes scenes ed_10, ed_100, ed_500 and ed_2000 into <project>/assets/scenes:
that many empty objects in one layer, out of view, so that only the Hierarchy
panel grows. Use a copy of projects/demo, then bake it.

  editor_scenes.py <project>
"""
import json,os,sys
out=os.path.join(sys.argv[1],'assets/scenes')
nid=[1]
def obj(name,comps):
    nid[0]+=1
    return {'children':[],'class':'Object','components':comps,'fields':{'name':name},'id':'#%08x'%(0x20000000+nid[0]),'key':name}
def pose(x,y): return {'class':'PoseComponent','fields':{'position':[x,y,0.0]}}
cam=lambda:obj('Main Camera',[{'class':'CameraComponent','fields':{'orthographic_size':180.0,'priority':0}},pose(0,0)])
for n in (10,100,500,2000):
    nid[0]=1
    os_=[cam(),obj('Ambient',[{'class':'LightComponent','fields':{'light_type':'Ambient','intensity':0.9}},pose(0,0)])]
    os_+=[obj('E%d'%i,[pose(5000+i,5000)]) for i in range(n)]
    nm='ed_%d'%n
    json.dump({'toolchain':'scene','sources':[{'role':'scene','path':nm+'.scene'}]},open(os.path.join(out,nm+'.meta'),'w'))
    json.dump({'fields':{'cell_size':32.0},'genie_scene':1,'layers':[{'class':'Layer','fields':{'name':'World','order':1,'sort_mode':'YSort'},'key':'World','objects':os_}]},open(os.path.join(out,nm+'.scene'),'w'))
