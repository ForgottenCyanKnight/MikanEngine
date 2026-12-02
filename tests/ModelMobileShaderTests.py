"""Check compiled model shader ABI against Vulkan's guaranteed mobile limits.

Uses SPIR-V instructions, not source regexes; no GPU/device is required.
Run after CompileShaders: python3 tests/ModelMobileShaderTests.py engine/shaders/spv
"""
import struct,sys
from pathlib import Path
class Module:
 def __init__(self,path):
  data=Path(path).read_bytes();w=struct.unpack('<%dI'%(len(data)//4),data);assert w[0]==0x07230203,path
  self.types={};self.variables={};self.decorations={};self.offsets={}
  at=5
  while at<len(w):
   count,op=w[at]>>16,w[at]&65535;a=w[at+1:at+count];assert count
   if op in (21,22,23,24,29,30,32):self.types[a[0]]=(op,a[1:])
   elif op==59:self.variables[a[1]]=(a[0],a[2])
   elif op==71:self.decorations.setdefault(a[0],{})[a[1]]=a[2:]
   elif op==72 and a[2]==35:self.offsets[(a[0],a[1])]=a[3]
   at+=count
 def locations(self,storage):return sorted(self.decorations[i][30][0] for i,(_,s) in self.variables.items() if s==storage and 30 in self.decorations.get(i,{}))
 def size(self,t):
  op,a=self.types[t]
  if op in (21,22):return a[0]//8
  if op in (23,24):return self.size(a[0])*a[1]
  if op==32:return self.size(a[1])
  if op==30:return max((self.offsets[(t,i)]+self.size(x) for i,x in enumerate(a)),default=0)
  raise AssertionError(('unexpected push type',op))
 def push(self):return max((self.size(t) for t,s in self.variables.values() if s==9),default=0)
 def binding(self,set_,binding):
  return next((self.types[t][1][1] for i,(t,_) in self.variables.items() if self.decorations.get(i,{}).get(34,(0,))[0]==set_ and self.decorations.get(i,{}).get(33,(-1,))[0]==binding),None)
root=Path(sys.argv[1] if len(sys.argv)>1 else 'engine/shaders/spv')
for rel in ['gbuffer/model.vert.spv','gbuffer/model_indirect.vert.spv','gbuffer/depth/zprepass.vert.spv','debug/preview.vert.spv']:
 m=Module(root/rel);assert m.push()<=64,(rel,'material push range exceeded')
 frame=m.binding(0,7);assert frame is not None,(rel,'frame UBO missing')
 assert [m.offsets[(frame,i)] for i in range(len(m.types[frame][1]))]==[0,64,128,144][:len(m.types[frame][1])],(rel,'C++/GLSL frame layout mismatch')
 assert max(m.locations(1),default=0)<16,(rel,'vertex attribute limit')
for rel in ['gbuffer/model.vert.spv','gbuffer/depth/zprepass.vert.spv','shadow/shadow_depth.vert.spv']:
 m=Module(root/rel);assert m.locations(1)==list(range(7) if rel=='gbuffer/model.vert.spv' else range(6)),(rel,m.locations(1));assert m.binding(1,0) is not None
 block=m.binding(1,0);array=m.types[block][1][0];assert m.decorations[array][6]==(192,),(rel,"C++/GLSL instance stride mismatch")
 assert m.push()<=128,(rel,'push constant limit')
for rel in ['gbuffer/model.frag.spv','gbuffer/depth/model_zprepass.frag.spv','shadow/shadow_depth.frag.spv','shadow/csm_depth.frag.spv']:
 assert Module(root/rel).push()<=128,rel
for rel in ['gbuffer/model.frag','gbuffer/pmx.frag','gbuffer/terrain.frag','gbuffer/voxel/voxel.frag','gbuffer/voxel/voxel_mesh.frag']:
 for suffix in ['.spv.mobile.spv','.spv.mobile.spv.triangle_debug.spv']:
  m=Module(root/(rel+suffix));assert max(m.locations(3),default=0)<4,(rel,'mobile MRT limit');assert m.push()<=128,(rel,'mobile push limit')
print('PASS: compiled model shaders use <=128B pushes, at most seven vertex inputs, aligned frame UBOs, instance SSBOs and four mobile MRT outputs')
