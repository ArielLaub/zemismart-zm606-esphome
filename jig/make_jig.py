# Solderless flashing jig for ESP-12-shaped modules (UAM026), Dupont pins instead of pogo pins, two-colour labels.
# Remix of "ESP-12E/F, CB3S Programmer Jig (Pogo Pins)" by CaptAngry, https://www.printables.com/model/1190569 (CC BY-NC 4.0).
# Get the original .3mf there and unzip it, then:
#   blender -b -P make_jig.py -- <unzipped>/3D/3dmodel.model out.3mf 1.35 -        ("-" = no pictures, or a folder for them)
# 1.35 = hole diameter in mm for GND / EN / 3V3; TR below = TX / RX.
import bpy,sys,math,bmesh
from mathutils import Vector,Matrix
import xml.etree.ElementTree as ET
src,out,dia,render=sys.argv[sys.argv.index('--')+1:]; dia=float(dia)
bpy.ops.wm.read_factory_settings(use_empty=True)
m=[e for e in ET.parse(src).getroot().iter() if e.tag.endswith('}mesh')][0]
V=[tuple(float(v.get(k)) for k in 'xyz') for v in m.iter() if v.tag.endswith('}vertex')]
T=[tuple(int(t.get(k)) for k in('v1','v2','v3')) for t in m.iter() if t.tag.endswith('}triangle')]
me=bpy.data.meshes.new('jig'); me.from_pydata(V,[],T); jig=bpy.data.objects.new('jig',me); bpy.context.collection.objects.link(jig)
bm=bmesh.new(); bm.from_mesh(me); bmesh.ops.remove_doubles(bm,verts=bm.verts,dist=1e-5); bm.to_mesh(me); bm.free()
TOP,STEP=6.5,2.5
def rep(n):
    b=bmesh.new(); b.from_mesh(jig.data); print('STEP',n,'nm',sum(not e.is_manifold for e in b.edges),'verts',len(b.verts)); b.free()
def boolean(o,op='DIFFERENCE'):
    md=jig.modifiers.new('b','BOOLEAN'); md.object=o; md.operation=op; md.solver='MANIFOLD'
    bpy.context.view_layer.objects.active=jig; bpy.ops.object.modifier_apply(modifier='b'); nm=o.name; bpy.data.objects.remove(o); rep(nm)
def box(x0,x1,y0,y1,z0,z1):
    bpy.ops.mesh.primitive_cube_add(size=1,location=((x0+x1)/2,(y0+y1)/2,(z0+z1)/2)); o=bpy.context.object; o.scale=(x1-x0,y1-y0,z1-z0); bpy.ops.object.transform_apply(scale=True); return o
boolean(box(-5,25,-5,26,-3,STEP))
# name: x, y at the pad, tilt along y (deg). Seen from the pin side with the antenna up: x=18 is LEFT, x=2 is RIGHT
P={'TX':(2,17.03,6.5),'RX':(2,15.03,-6.5),'GND':(2,3.03,0),'EN':(18,13.03,0),'3V3':(18,3.03,0)}
TR=1.27   # TX / RX: snugger than the rest, so the tilted pins can't wander off their pads
for n,(x,y,t) in P.items():
    h=TR if n in('TX','RX') else dia
    R=Matrix.Rotation(math.radians(t),4,'X'); d=(R@Vector((0,0,-1))) ; p=Vector((x,y,TOP))
    if (d.y>0)!=(t>0) and t: d.y=-d.y
    q=(-d).to_track_quat('Z','Y')
    bpy.ops.mesh.primitive_cylinder_add(vertices=48,radius=h/2,depth=9,location=p+d*3); o=bpy.context.object; o.rotation_euler=q.to_euler(); boolean(o)
    e=p+d*((TOP-STEP)/-d.z)
    bpy.ops.mesh.primitive_cone_add(vertices=48,radius1=h/2+.75,radius2=h/2-.05,depth=1.6,location=e+d*.3); o=bpy.context.object; o.rotation_euler=q.to_euler(); boolean(o)
    print(n,'pad',(x,y),'entry y',round(e.y,2))
base=jig.copy(); base.data=jig.data.copy(); bpy.context.collection.objects.link(base); labels=[]
DEP=.6; OFF=.07

SW,CW,CH,ADV=.6,1.0,2.0,1.9     # stroke, centre-line width / height, advance (mm)
G={'T':[[(0,2),(1,2)],[(.5,2),(.5,0)]],'X':[[(0,0),(1,2)],[(0,2),(1,0)]],'R':[[(0,0),(0,2),(.7,2),(1,1.75),(1,1.25),(.7,1),(0,1)],[(.5,1),(1,0)]],
 'G':[[(1,1.7),(.75,2),(.25,2),(0,1.7),(0,.3),(.25,0),(.75,0),(1,.3),(1,.9),(.6,.9)]],'N':[[(0,0),(0,2),(1,0),(1,2)]],'D':[[(0,0),(0,2),(.6,2),(1,1.6),(1,.4),(.6,0),(0,0)]],
 'E':[[(1,2),(0,2),(0,0),(1,0)],[(0,1),(.8,1)]],'3':[[(0,1.75),(.3,2),(.75,2),(1,1.75),(1,1.3),(.7,1.03),(.4,1.03)],[(.7,1.03),(1,.75),(1,.25),(.75,0),(.3,0),(0,.25)]],
 'V':[[(0,2),(.5,0),(1,2)]],'A':[[(0,0),(.5,2),(1,0)],[(.2,.6),(.8,.6)]]}
def join(k,o,op):
    md=k.modifiers.new('u','BOOLEAN'); md.object=o; md.operation=op; md.solver='MANIFOLD'
    bpy.context.view_layer.objects.active=k; bpy.ops.object.modifier_apply(modifier='u')
def text(s,x,y,al):
    w=(len(s)-1)*ADV+CW; x0={'RIGHT':-w-SW/2,'LEFT':SW/2,'CENTER':-w/2}[al]; o=None
    for n,ch in enumerate(s):
        for line in G[ch]:
            q=[(x-(x0+n*ADV+a),y+b-CH/2) for a,b in line]; sh=[]
            for a in q:
                bpy.ops.mesh.primitive_cylinder_add(vertices=32,radius=SW/2,depth=2*DEP,location=(a[0],a[1],STEP)); sh.append(bpy.context.object)
            for a,b in zip(q,q[1:]):
                bpy.ops.mesh.primitive_cube_add(size=1,location=((a[0]+b[0])/2,(a[1]+b[1])/2,STEP)); c=bpy.context.object
                c.scale=(math.dist(a,b),SW*.998,2*DEP); c.rotation_euler=(0,0,math.atan2(b[1]-a[1],b[0]-a[0])); sh.append(c)
            for c in sh:
                bpy.context.view_layer.update(); c.data.transform(c.matrix_world); c.matrix_world=Matrix()
                if o is None: o=c
                else: join(o,c,'UNION'); bpy.data.objects.remove(c)
    k=o.copy(); k.data=o.data.copy(); bpy.context.collection.objects.link(k); join(k,base,'INTERSECT'); labels.append(k); boolean(o)
LY={'TX':17.6,'RX':14.45,'GND':3.75,'EN':13.03,'3V3':3.75}
for n,(x,y,t) in P.items(): text(n,3.95 if x==2 else 16.05,LY[n],'RIGHT' if x==2 else 'LEFT')
text('ANT',11.6,18.0,'CENTER')
me=jig.data; bm=bmesh.new(); bm.from_mesh(me); print('STEP final-raw',sum(not e.is_manifold for e in bm.edges)); bmesh.ops.triangulate(bm,faces=bm.faces)
seen=set(); isl=0
for v in bm.verts:
    if v in seen: continue
    isl+=1; st=[v]; seen.add(v)
    while st:
        for e in st.pop().link_edges:
            for w in e.verts:
                if w not in seen: seen.add(w); st.append(w)
print('dia',dia,'non-manifold',sum(not e.is_manifold for e in bm.edges),'bodies',isl,'volume',round(bm.calc_volume(),1)); bm.to_mesh(me); bm.free()
dg=bpy.context.evaluated_depsgraph_get(); dg.update()
for n,(x,y,t) in P.items():   # a 0.905 mm round (the square pin's corners) must slide through
    p=Vector((x,y,TOP)); d=Vector((0,math.tan(math.radians(t)),-1)).normalized(); bad=0
    for k in range(16):
        a=k*math.pi/8; s=p+Vector((math.cos(a)*.4525,math.sin(a)*.4525,0))-d*3
        bad+=jig.ray_cast(s,d,distance=14)[0]
    print(n,'pin path blocked rays',bad)

import zipfile
def tri(o):
    b=bmesh.new(); b.from_mesh(o.data); bmesh.ops.triangulate(b,faces=b.faces); r=([tuple(v.co) for v in b.verts],[tuple(v.index for v in f.verts) for f in b.faces],sum(not e.is_manifold for e in b.edges),b.calc_volume()); b.free(); return r
for l in labels:
    l.data.transform(l.matrix_world); l.matrix_world=Matrix()
bpy.context.view_layer.update()
deep=[]
for l in labels:
    for v in l.data.vertices:
        if v.co.z>STEP+DEP-.01:
            h,loc,n,_=base.ray_cast(Vector((v.co.x+.01,v.co.y+.01,STEP+.01)),Vector((0,0,1))); deep.append(loc.z-STEP if h else 99)
print('min plate thickness under labels',round(min(deep),2))
M=Matrix.Translation((0,0,-STEP))
LV,LT,nm,vol=[],[],0,0
for l in labels:
    v,f,n,q=tri(l); k=len(LV); LV+=v; LT+=[tuple(i+k for i in x) for x in f]; nm+=n; vol+=q
JV,JT,jn,jv=tri(jig); bv=tri(base)[3]
print('labels',len(labels),'non-manifold',nm,'vol',round(vol,2),'| body nm',jn,'| body+labels-original vol',round(jv+vol-bv,4))
from collections import Counter
print('bed contact z',round(min((M@Vector(v)).z for v in JV),3),'height',round(max((M@Vector(v)).z for v in JV),2)); oh=Counter()
AV,AT,_,_=tri(base)
for f in AT:
    p=[M@Vector(AV[i]) for i in f]; n=(p[1]-p[0]).cross(p[2]-p[0]); a=n.length/2
    if a>0 and n.z/(2*a)<-.72 and min(q.z for q in p)>.02: oh[round(min(q.z for q in p),1)]+=a
print('overhang area >45deg mm2',round(sum(oh.values()),2),dict(oh)); print('flat bed face mm2',round(sum((M@Vector(AV[f[1]])-M@Vector(AV[f[0]])).cross(M@Vector(AV[f[2]])-M@Vector(AV[f[0]])).length/2 for f in AT if all(abs(AV[i][2]-STEP)<1e-3 for i in f)),1))
def mesh(i,name,V,T,mat):
    V=[M@Vector(v) for v in V]
    return f'<object id="{i}" name="{name}" type="model" pid="1" pindex="{mat}"><mesh><vertices>'+''.join(f'<vertex x="{v.x:.5f}" y="{v.y:.5f}" z="{v.z:.5f}"/>' for v in V)+'</vertices><triangles>'+''.join(f'<triangle v1="{a}" v2="{b}" v3="{c}"/>' for a,b,c in T)+'</triangles></mesh></object>'
x='<?xml version="1.0" encoding="UTF-8"?><model unit="millimeter" xml:lang="en-US" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02" xmlns:BambuStudio="http://schemas.bambulab.com/package/2021"><resources><basematerials id="1"><base name="Body" displaycolor="#FFFFFFFF"/><base name="Labels" displaycolor="#000000FF"/></basematerials>'+mesh(2,'Body',JV,JT,0)+mesh(3,'Labels',LV,LT,1)+'<object id="4" name="ESP12 jig" type="model"><components><component objectid="2"/><component objectid="3"/></components></object></resources><build><item objectid="4" transform="1 0 0 0 1 0 0 0 1 118 118 0"/></build></model>'
cfg='<?xml version="1.0" encoding="UTF-8"?><config><object id="4"><metadata key="name" value="ESP12 jig"/><metadata key="extruder" value="1"/>'+''.join(f'<part id="{i}" subtype="normal_part"><metadata key="name" value="{n}"/><metadata key="matrix" value="1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1"/><metadata key="extruder" value="{e}"/></part>' for i,n,e in((2,'Body',1),(3,'Labels (black)',2)))+'</object></config>'
with zipfile.ZipFile(out,'w',zipfile.ZIP_DEFLATED) as z:
    z.writestr('[Content_Types].xml','<?xml version="1.0" encoding="UTF-8"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/><Default Extension="config" ContentType="text/xml"/></Types>')
    z.writestr('_rels/.rels','<?xml version="1.0" encoding="UTF-8"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Target="/3D/3dmodel.model" Id="rel-1" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/></Relationships>')
    z.writestr('3D/3dmodel.model',x); z.writestr('Metadata/model_settings.config',cfg)
for o,c in((jig,(.85,.85,.85,1)),*((l,(0,0,0,1)) for l in labels)): o.color=c
base.hide_render=True; bpy.context.scene.display.shading.color_type='OBJECT'
if render!='-':
    s=bpy.context.scene; s.render.engine='BLENDER_WORKBENCH'; s.render.resolution_x=1000; s.render.resolution_y=1000; s.display.shading.show_cavity=True; s.display.shading.cavity_type='BOTH'
    c=bpy.data.cameras.new('c'); co=bpy.data.objects.new('c',c); s.collection.objects.link(co); s.camera=co; c.type='ORTHO'; ctr=Vector((10,10.25,3))
    for nm,d,sc in(('pinside',(0,0,-1),24),('angle',(.6,-.7,-1),30)):
        d=Vector(d).normalized(); co.location=ctr+d*60; co.rotation_euler=(-d).to_track_quat('-Z','Y').to_euler()
        if nm=='pinside': co.rotation_euler=(0,math.pi,0)
        c.ortho_scale=sc; s.render.filepath=f'{render}/{nm}.png'; bpy.ops.render.render(write_still=True)
