"""Import the same-author OHOS prototype's authored scenes into MikanEngine.

Only selected rawfile dependencies, offline HTML and source notices are copied;
SDL/OHOS SDK, native renderer code and platform binaries are not runtime assets.
Scene geometry retains the source loader's max-extent-2 normalization. Source
static box collision is exported separately so that model centering does not
move collision bodies or silently rotate an authored AABB.
"""
from __future__ import annotations
import argparse
import base64
import copy
import hashlib
import json
import shutil
import struct
import subprocess
import zlib
from pathlib import Path

import numpy as np

PROJECT = Path(__file__).resolve().parents[1]
SCENES = ('main', 'arena', 'parkour', 'physics_parkour', 'workshop', 'forest_test', 'terrain_demo')
GAME = 'ohos-3d-prototype'
NO_PARENT = 0xffffffff
ACTOR_SOURCE = 'models/Quaternius/AnimationLibrary_Standard.glb'
ACTOR_RUNTIME = 'models/Quaternius/AnimationLibrary_Standard.runtime.glb'


def logical_asset_path(source):
    return 'assets/' + (ACTOR_RUNTIME if source == ACTOR_SOURCE else source)


def cook_actor(source, destination):
    """Recolor joint-gap geometry exactly like both source RHIs.

    Bone hierarchy, accessor indices, buffers and all animation samples remain
    byte-equivalent. Keeping the BIN chunk untouched avoids lossy re-export.
    """
    model = Gltf(source)
    materials = model.json.get('materials', [])
    helper_materials = {i for i, material in enumerate(materials) if 'joint' in material.get('name','').lower()}
    body_material = next(i for i, material in enumerate(materials) if 'joint' not in material.get('name','').lower())
    recolored = 0
    for mesh in model.json.get('meshes', []):
        for primitive in mesh['primitives']:
            if primitive.get('material') in helper_materials:
                primitive['material'] = body_material
                recolored += 1
    document = json.dumps(model.json, separators=(',', ':'), ensure_ascii=False).encode('utf-8')
    document += b' ' * (-len(document) % 4)
    data = source.read_bytes()
    cursor, binary_chunks = 12, []
    while cursor < len(data):
        size, kind = struct.unpack_from('<II', data, cursor)
        if kind != 0x4e4f534a:
            binary_chunks.append(data[cursor:cursor+8+size])
        cursor += 8 + size
    body = struct.pack('<II', len(document), 0x4e4f534a) + document + b''.join(binary_chunks)
    destination.write_bytes(struct.pack('<III', 0x46546c67, 2, 12+len(body)) + body)
    cooked = Gltf(destination)
    assert model.json['animations'] == cooked.json['animations']
    assert model.json['skins'] == cooked.json['skins']
    assert model.json['nodes'] == cooked.json['nodes']
    assert model.buffers == cooked.buffers
    return recolored


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2, allow_nan=False) + '\n')


def quat_matrix(q):
    x, y, z, w = map(float, q)
    norm = np.linalg.norm([x, y, z, w])
    if norm < 1e-12:
        return np.eye(3)
    x, y, z, w = np.array([x, y, z, w]) / norm
    return np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
                     [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
                     [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]])


def node_matrix(node):
    if 'matrix' in node:
        return np.array(node['matrix'], dtype=np.float64).reshape(4, 4, order='F')
    result = np.eye(4)
    result[:3, :3] = quat_matrix(node.get('rotation', [0, 0, 0, 1])) @ np.diag(node.get('scale', [1, 1, 1]))
    result[:3, 3] = node.get('translation', [0, 0, 0])
    return result


def write_png_rgba(path, pixels):
    """Store exact RGBA8 bytes without color conversion or quantization."""
    height, width, channels = pixels.shape
    assert channels == 4 and pixels.dtype == np.uint8
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff)
    rows = b''.join(b'\0' + row.tobytes() for row in pixels)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>2I5B', width, height, 8, 6, 0, 0, 0)) +
                     chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b''))


def bake_source_ibl(reference, project):
    """Bake the reference's own fixed irradiance/GGX sample patterns.

    Data is little-endian linear RGBA16F, face order +X,-X,+Y,-Y,+Z,-Z,
    with level offsets recorded explicitly. No runtime libktx is required.
    Cube filtering follows the reference CPU fallback's width-1 bilinear
    sampler; integration equations/sample positions follow its GPU shaders.
    """
    from PIL import Image
    raw = reference/'ohos-project/entry/src/main/resources/rawfile'
    shader_dir = reference/'ohos-project/entry/src/main/cpp/application/shaders'
    names = ('right', 'left', 'top', 'bottom', 'front', 'back')
    signature = hashlib.sha256(b'ohos-source-ibl-v1' + b''.join((raw/'skybox'/f'{n}.jpg').read_bytes() for n in names) +
        (shader_dir/'scene_ibl_irradiance.frag').read_bytes() + (shader_dir/'scene_ibl_prefilter.frag').read_bytes()).hexdigest()
    output = project/'assets/skybox/ibl'
    output.mkdir(parents=True, exist_ok=True)
    metadata_path = output/'source-ibl.json'
    if metadata_path.exists():
        cached = json.loads(metadata_path.read_text())
        if cached.get('signature') == signature and all((project/v['path']).is_file() for v in cached['textures'].values()):
            attach_irradiance_sh(cached, project)
            write_json(metadata_path, cached)
            return
    faces = np.stack([np.asarray(Image.open(raw/'skybox'/f'{n}.jpg').convert('RGB'), dtype=np.float32)/255 for n in names])
    height, width = faces.shape[1:3]
    def normalize(a):
        return a/np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-20)
    def face_vectors(face, size):
        uv = (np.arange(size, dtype=np.float32)+.5)/size*2-1
        u, v = np.meshgrid(uv, uv)
        one = np.ones_like(u)
        values = ((one,-v,-u),(-one,-v,u),(u,one,v),(u,-one,-v),(u,-v,one),(-u,-v,-one))[face]
        return normalize(np.stack(values,axis=-1).reshape(-1,3))
    def sample(direction):
        shape = direction.shape
        d = direction.reshape(-1,3)
        x,y,z=d.T;ax,ay,az=np.abs(d).T
        xf=(ax>=ay)&(ax>=az);yf=(~xf)&(ay>=az);zf=(~xf)&(~yf)
        face=np.empty(len(d),dtype=np.int32);u=np.empty(len(d),np.float32);v=u.copy()
        for mask,index,uu,vv,denom in ((xf&(x>=0),0,-z,-y,ax),(xf&(x<0),1,z,-y,ax),
                (yf&(y>=0),2,x,z,ay),(yf&(y<0),3,x,-z,ay),(zf&(z>=0),4,x,-y,az),(zf&(z<0),5,-x,-y,az)):
            face[mask]=index;u[mask]=uu[mask]/denom[mask];v[mask]=vv[mask]/denom[mask]
        px=np.clip((u*.5+.5)*(width-1),0,width-1);py=np.clip((v*.5+.5)*(height-1),0,height-1)
        x0=px.astype(np.int32);y0=py.astype(np.int32);x1=np.minimum(x0+1,width-1);y1=np.minimum(y0+1,height-1)
        tx=(px-x0)[:,None];ty=(py-y0)[:,None]
        color=((faces[face,y0,x0]*(1-tx)+faces[face,y0,x1]*tx)*(1-ty)+
               (faces[face,y1,x0]*(1-tx)+faces[face,y1,x1]*tx)*ty)
        return np.power(np.maximum(color,0),2.2).astype(np.float32).reshape(shape)
    def pack_face(color):
        return np.c_[color,np.ones(len(color),dtype=np.float32)].astype('<f2').tobytes()
    textures = {}
    # Float32 +=.05 mirrors the source GLSL/C++ loops, including their endpoints.
    angles=[];phi=np.float32(0)
    while phi < np.float32(2*np.pi):
        theta=np.float32(0)
        while theta < np.float32(.5*np.pi):
            angles.append((np.sin(theta)*np.cos(phi),np.sin(theta)*np.sin(phi),np.cos(theta),np.cos(theta)*np.sin(theta)))
            theta+=np.float32(.05)
        phi+=np.float32(.05)
    samples=np.asarray(angles,dtype=np.float32);irradiance=bytearray()
    for face in range(6):
        vectors=face_vectors(face,32);colors=[]
        for start in range(0,len(vectors),32):
            n=vectors[start:start+32];up=np.where((np.abs(n[:,1])<.999)[:,None],[0,1,0],[1,0,0]).astype(np.float32)
            right=normalize(np.cross(up,n));up=np.cross(n,right)
            dirs=right[:,None,:]*samples[None,:,0,None]+up[:,None,:]*samples[None,:,1,None]+n[:,None,:]*samples[None,:,2,None]
            color=np.sum(sample(dirs)*samples[None,:,3,None],axis=1,dtype=np.float32)*(np.float32(np.pi)/len(samples))
            colors.append(color)
        irradiance+=pack_face(np.concatenate(colors))
    irradiance_file=output/'source-irradiance.rgba16f';irradiance_file.write_bytes(irradiance)
    textures['irradiance']=dict(path=str(irradiance_file.relative_to(project)),width=32,height=32,format='R16G16B16A16_SFLOAT',
        faces=6,levels=[dict(level=0,width=32,height=32,offset=0,length=len(irradiance))],sha256=sha(irradiance_file))
    prefiltered=bytearray();levels=[]
    hammersley=[]
    for index in range(64):
        bits=int(f'{index:032b}'[::-1],2)
        hammersley.append((index/64,bits*2.3283064365386963e-10))
    xi=np.asarray(hammersley,dtype=np.float32)
    for level in range(6):
        size=128>>level;rough=np.float32(level/5);alpha=rough*rough
        phi=np.float32(2*np.pi)*xi[:,0];ct=np.sqrt((1-xi[:,1])/(1+(alpha*alpha-1)*xi[:,1]));st=np.sqrt(np.maximum(0,1-ct*ct))
        h=np.stack((st*np.cos(phi),st*np.sin(phi),ct),axis=-1)
        start_offset=len(prefiltered)
        for face in range(6):
            vectors=face_vectors(face,size);colors=[]
            for start in range(0,len(vectors),2048):
                n=vectors[start:start+2048];up=np.where((np.abs(n[:,2])<.999)[:,None],[0,0,1],[1,0,0]).astype(np.float32)
                tangent=normalize(np.cross(up,n));bitangent=np.cross(n,tangent)
                half=normalize(tangent[:,None,:]*h[None,:,0,None]+bitangent[:,None,:]*h[None,:,1,None]+n[:,None,:]*h[None,:,2,None])
                light=normalize(2*np.sum(n[:,None,:]*half,axis=-1,keepdims=True)*half-n[:,None,:])
                weight=np.maximum(np.sum(n[:,None,:]*light,axis=-1),0)
                color=np.sum(sample(light)*weight[:,:,None],axis=1,dtype=np.float32)/np.maximum(weight.sum(axis=1,keepdims=True),1e-4)
                colors.append(color)
            prefiltered+=pack_face(np.concatenate(colors))
        levels.append(dict(level=level,width=size,height=size,offset=start_offset,length=len(prefiltered)-start_offset,roughness=float(rough)))
    prefilter_file=output/'source-prefilter.rgba16f';prefilter_file.write_bytes(prefiltered)
    textures['prefilter']=dict(path=str(prefilter_file.relative_to(project)),width=128,height=128,format='R16G16B16A16_SFLOAT',
        faces=6,levels=levels,sha256=sha(prefilter_file))
    result = dict(signature=signature,reference='MikanEngine-ohos 26b899c',faceOrder=['+X','-X','+Y','-Y','+Z','-Z'],
        rowOrder='source Vulkan face rows, no Y flip',colorSpace='linear RGB, pow(source sRGB,2.2)',samples=dict(irradiance=len(samples),prefilter=64),
        algorithm='source GPU sample positions/integration with source CPU fallback bilinear cube lookup',textures=textures)
    attach_irradiance_sh(result, project)
    write_json(metadata_path, result)


def attach_irradiance_sh(metadata, project):
    info = metadata['textures']['irradiance']
    size = info['width']
    pixels = np.frombuffer((project/info['path']).read_bytes(), dtype='<f2').astype(np.float64).reshape(6,size,size,4)
    uv = (np.arange(size,dtype=np.float64)+.5)/size*2-1
    u,v = np.meshgrid(uv,uv);one=np.ones_like(u)
    face_directions=((one,-v,-u),(-one,-v,u),(u,one,v),(u,-one,-v),(u,-v,one),(-u,-v,-one))
    directions=np.stack([np.stack(values,axis=-1) for values in face_directions])
    directions/=np.linalg.norm(directions,axis=-1,keepdims=True)
    x,y,z=np.moveaxis(directions,-1,0)
    basis=np.stack((np.full_like(x,.282095),-.488603*y,.488603*z,-.488603*x,1.092548*x*y,
        -1.092548*y*z,.315392*(3*z*z-1),-1.092548*x*z,.546274*(x*x-y*y)))
    weights=(1+u*u+v*v)**-1.5
    weights*=4*np.pi/(6*weights.sum())
    coefficients=np.einsum('kfij,fijc,ij->kc',basis,pixels[:,:,:,:3],weights)
    info['shIrradiance27']=coefficients.reshape(-1).tolist()
    info['shProjection']='irradiance already convolved; direct SH9 solid-angle projection, coefficient-major RGB'


def split_source_post(text):
    """Resolve AgX once per pixel, then run the source FXAA on cached LDR.

    Display scale is stored in the first target so bypassing FXAA keeps the
    original final brightness. Undo only that scale for FXAA's luma thresholds;
    edge directions, search distances and subpixel weights remain unchanged.
    """
    fxaa_start = text.index('float FxaaLuma(')
    main_start = text.index('void main()', fxaa_start)
    tone = text[:fxaa_start]
    old_comment = '''// Final GLES-equivalent resolve: the Vulkan bloom chain renders the six
// downsample and five upsample targets before this pass, then this pass
// combines the linear scene and the half-resolution bloom result, applies
// AgX/sRGB and performs the final LDR neighbourhood resolve.'''
    tone = tone.replace(old_comment, '''// Resolve the linear scene and bloom into dithered AgX/sRGB once per pixel.
// FXAA is a separate LDR pass: neighbourhood taps never repeat tonemapping.''')
    tone += '''void main()
{
    outColor = vec4(clamp(ResolveLdr(vTexCoord) * 0.98, vec3(0.0), vec3(1.0)), 1.0);
}
'''
    fxaa_body = text[fxaa_start:main_start]
    assert 'return FxaaLuma(ResolveLdr(uv));' in fxaa_body
    assert 'return ResolveLdr(uv);' in fxaa_body
    fxaa_body = fxaa_body.replace('return FxaaLuma(ResolveLdr(uv));',
        'return FxaaLuma(SampleLdr(uv) * (1.0 / 0.98));')
    fxaa_body = fxaa_body.replace('return ResolveLdr(uv);', 'return SampleLdr(uv);')
    fxaa = '''// Source 26b899c FXAA 3.11; samples the cached AgX/sRGB target.
#version 450
precision highp float;
precision highp int;
layout(binding = 0) uniform sampler2D sceneTexture;
layout(push_constant) uniform ProjectPush {
 vec4 cameraPos;vec4 sunDir;vec4 lightColor;vec4 frameInfo;vec4 moonLight;
 vec4 parameters[3];
} pc;
layout(location = 0) in vec2 vTexCoord;
layout(location = 0) out vec4 outColor;

vec3 SampleLdr(vec2 uv)
{
    return texture(sceneTexture, clamp(uv, vec2(0.0), vec2(1.0))).rgb;
}

'''+fxaa_body+'''void main()
{
    vec3 color = SampleLdr(vTexCoord);
    if (int(pc.parameters[0].x) != 0) {
        color = FXAA311(color, vTexCoord, 1.0 / vec2(textureSize(sceneTexture, 0)));
    }
    // The source final 0.98 display scale is already stored in tonemap.
    outColor = vec4(clamp(color, vec3(0.0), vec3(1.0)), 1.0);
}
'''
    return tone, fxaa


def build_source_render(reference, project, scenes):
    """Bake source constants; the shared project GLSL retains source formulas."""
    app = reference / 'ohos-project/entry/src/main/cpp/application'
    raw = reference / 'ohos-project/entry/src/main/resources/rawfile'
    source_shaders = app / 'shaders'
    glsl = project / 'shaders/glsl'
    glsl.mkdir(parents=True, exist_ok=True)
    import re
    push = '''layout(push_constant) uniform ProjectPush {
 vec4 cameraPos;vec4 sunDir;vec4 lightColor;vec4 frameInfo;vec4 moonLight;
 vec4 parameters[3];
} pc;'''
    for name in ('bloom_threshold', 'bloom_down', 'bloom_up', 'post'):
        text = (source_shaders/f'scene_{name}.frag').read_text()
        text = re.sub(r'layout\(push_constant\) uniform PostProcessPushConstants\s*\{.*?\} post;', push, text, flags=re.S)
        text = text.replace('layout(set = 2, binding = ', 'layout(binding = ')
        if name == 'bloom_threshold':
            text = text.replace('post.params.x', '1.0').replace('post.params.y', '0.5')
        if name == 'post':
            text = text.replace('post.params.x', '1.3').replace('post.params.y', 'pc.parameters[0].y')
            text = text.replace('post.params.zw', '(1.0/vec2(textureSize(sceneTexture,0)))')
            text = text.replace('post.params.z', '(1.0/float(textureSize(sceneTexture,0).x))')
            text = text.replace('post.params.w', '(1.0/float(textureSize(sceneTexture,0).y))')
            text = text.replace('post.fxaaEnabled', 'int(pc.parameters[0].x)')
        text = '// Source 26b899c; descriptor/push ABI adapted only.\n' + text
        if name == 'post':
            text, fxaa = split_source_post(text)
            (glsl/'source_fxaa.frag').write_text(fxaa)
        (glsl/f'source_{name}.frag').write_text(text)
    # Preserve all nine authored periodic mip levels. A wrapped one-texel gutter
    # lets the hardware bilinear sampler reproduce each level, including seams,
    # without four texelFetch calls and integer wrapping in every octave.
    normal = (raw/'WaterNormalMip.bin').read_bytes()
    assert normal[:4] == b'WNRM' and struct.unpack_from('<4I', normal, 4) == (1, 256, 32, 9)
    atlas = np.zeros((530, 258, 4), dtype=np.uint8)
    offset, top, levels = 20, 0, []
    for level in range(9):
        size = 256 >> level
        values = np.frombuffer(normal, dtype=np.uint8, count=size*size*4, offset=offset).reshape(size, size, 4)
        atlas[top:top+size+2, :size+2] = np.pad(values, ((1,1),(1,1),(0,0)), mode='wrap')
        assert atlas[top+1:top+size+1, 1:size+1].tobytes() == normal[offset:offset+size*size*4]
        levels.append(dict(level=level, width=size, top=top+1, left=1,
            sha256=hashlib.sha256(values.tobytes()).hexdigest()))
        offset += size*size*4
        top += size+2
    assert offset == len(normal)
    # TexturePool's PNG uploader reverses row order. Pre-reverse the atlas so
    # GPU texel (x,top+y) matches the source raw mip byte order exactly.
    write_png_rgba(project/'assets/water/source-normal-atlas.png', atlas[::-1])
    write_json(project/'assets/water/source-normal-atlas.json', dict(source='WaterNormalMip.bin',
        sourceSha256=sha(raw/'WaterNormalMip.bin'), lossless=True, periodicGutter=1,
        width=258, height=530, levels=levels))
    def number(value):
        text = format(float(value), '.9g')
        return text if '.' in text or 'e' in text else text+'.0'
    def vec(values):
        return 'vec4('+','.join(number(v) for v in values)+')'
    def scene_constants(scene):
        game, water = scene.get('gameplay', {}), scene.get('water', {})
        portals = list(game.get('portals', []))
        if 'portal' in game:
            portals.append(game['portal'])
        assert len(portals) <= 8 and len(game.get('savePoints', [])) <= 16
        positions = [[p['position'][0], p['position'][1]+.44, p['position'][2], 0] for p in portals]
        colors = [p.get('color', [.08,.85,.4])+[p.get('opacity',.32)] for p in portals]
        saves = [[p[0], p[1]-.98, p[2], 0] for p in game.get('savePoints', [])]
        size = water.get('size', 128)
        center, extents = water.get('center',[0,0,0]), water.get('halfExtents',[0,0,0])
        bounds = [center[0],center[2],extents[0] if extents[0]>0 else size*.5,extents[2] if extents[2]>0 else size*.5]
        parameters = [water.get('height',-2.6),size*.5,water.get('roughness',.08),1 if water.get('enabled',False) else 2]
        color = water.get('color',[.035,.18,.22])+[1 if game.get('demoPropsEnabled',True) else 0]
        return dict(bounds=bounds, parameters=parameters, color=color,
            positions=positions, colors=colors, saves=saves)
    constants = [scene_constants(scene) for scene in scenes.values()]
    def source_wrapper(name, active=None):
        # Dynamic indexing of a const array of large structs generated dozens
        # of multi-KiB Function arrays per fragment. Game profiles already have
        # one shader per area; specialize those constants and use immediate
        # switch returns for the editor's area selection. No private arrays.
        wrapper = '#version 450\n#extension GL_GOOGLE_include_directive : require\n'
        wrapper += '// Generated from original '+name+'.source; do not hand edit scene constants.\n'
        functions = []
        def switch(return_type, function, argument, expression, cases, fallback):
            nonlocal wrapper
            wrapper += return_type+' '+function+'('+argument+');\n'
            functions.append(return_type+' '+function+'('+argument+'){switch('+expression+'){'+
                ''.join('case '+str(key)+':return '+value+';' for key,value in cases)+
                'default:return '+fallback+';}}\n')
        selection = 'clamp(int(pc.parameters[2].x),0,6)'
        for key, macro, function in (('bounds','SOURCE_WATER_BOUNDS','SourceWaterBounds'),
                ('parameters','SOURCE_WATER_PARAMETERS','SourceWaterParameters'),
                ('color','SOURCE_WATER_COLOR','SourceWaterColor')):
            if active is not None:
                wrapper += '#define '+macro+' '+vec(active[key])+'\n'
            else:
                switch('vec4',function,'',selection,
                    [(i,vec(value[key])) for i,value in enumerate(constants)],vec(constants[-1][key]))
                wrapper += '#define '+macro+' '+function+'()\n'
        for key, macro, function in (('positions','SOURCE_PORTAL_COUNT','SourcePortalCount'),
                ('saves','SOURCE_SAVE_COUNT','SourceSaveCount')):
            if active is not None:
                wrapper += '#define '+macro+' '+str(len(active[key]))+'\n'
            else:
                switch('int',function,'',selection,
                    [(i,str(len(value[key]))) for i,value in enumerate(constants)],str(len(constants[-1][key])))
                wrapper += '#define '+macro+' '+function+'()\n'
        for key, function in (('positions','SourcePortalPosition'),('colors','SourcePortalColor'),
                ('saves','SourceSavePosition')):
            if active is not None:
                cases = [(i,vec(value)) for i,value in enumerate(active[key])]
                expression = 'index'
            else:
                cases = [(area*32+i,vec(value)) for area,data in enumerate(constants)
                    for i,value in enumerate(data[key])]
                expression = '('+selection+')*32+index'
            switch('vec4',function,'int index',expression,cases,'vec4(0.)')
        wrapper += '#define SOURCE_STATIC_WATER '+str(-1 if active is None else int(active['parameters'][3]<1.5))+'\n'
        wrapper += '#define SOURCE_WATER_HEIGHT SOURCE_WATER_PARAMETERS.x\n#define SOURCE_WATER_HALF_SIZE SOURCE_WATER_PARAMETERS.y\n'
        wrapper += '#define SOURCE_WATER_ROUGHNESS SOURCE_WATER_PARAMETERS.z\n#define SOURCE_WATER_MODE SOURCE_WATER_PARAMETERS.w\n'
        return wrapper+'#include "source_scene.glsl"\n'+''.join(functions)
    (glsl/'source_scene_editor.frag').write_text(source_wrapper('editor'))
    for scene_index, (name, scene) in enumerate(scenes.items()):
        (glsl/f'source_scene_{name}.frag').write_text(source_wrapper(name,constants[scene_index]))
        def inp(slot, source, filtering='Linear', wrap='Clamp'):
            return dict(slot=slot, source=source, filter=filtering, wrap=wrap)
        def shader(name):
            return 'project:shaders/spv/'+name+'.frag.spv'
        passes = [dict(name='source_lighting', shader=shader('source_lighting'), format='rgba16f',
            parameters=[[1 if scene.get('gameplay',{}).get('demoPropsEnabled',True) else 0,0,0,0],[0,0,0,2]],
            inputs=[inp(0,'composite'),inp(1,'depth','Nearest'),inp(2,'gbuffer0','Nearest'),
                inp(3,'gbuffer1','Nearest'),inp(4,'gbuffer2','Nearest'),inp(5,'ibl'),inp(6,'irradiance'),
                inp(7,'texture:assets/BrdfLut.png'),inp(8,'csm','Nearest'),inp(10,'skybox')]),
            dict(name='source_scene', shader=shader('source_scene_'+name), format='rgba16f',
            parameters=[[0,0,0,-1],[0,1,0,0],[scene_index,0,0,0]], inputs=[inp(0,'composite'),inp(1,'depth','Nearest'),
                inp(2,'skybox'),inp(3,'texture:assets/water/source-normal-atlas.png','Linear')])]
        passes[1]['inputs'][0]['source']='pass:source_lighting'
        passes.append(dict(name='fsr2',shader='builtin:fsr2',format='rgba16f',
            inputs=[inp(0,'pass:source_scene')]))
        for level in range(6):
            passes.append(dict(name='bloom_down_'+str(level),group='bloom',scale=2**(-level-1),format='rgba16f',
                shader=shader('source_bloom_threshold' if level == 0 else 'source_bloom_down'),
                inputs=[inp(0,'pass:fsr2' if level==0 else 'pass:bloom_down_'+str(level-1))]))
        for level in reversed(range(5)):
            passes.append(dict(name='bloom_up_'+str(level),group='bloom',scale=2**(-level-1),format='rgba16f',
                shader=shader('source_bloom_up'),inputs=[inp(0,'pass:bloom_down_'+str(level)),
                    inp(1,'pass:bloom_down_5' if level==4 else 'pass:bloom_up_'+str(level+1))]))
        passes.append(dict(name='tonemap',shader=shader('source_post'),format='rgba8',parameters=[[1,.1,0,0]],
            inputs=[inp(0,'pass:fsr2'),inp(1,'pass:bloom_up_0')]))
        passes.append(dict(name='fxaa',shader=shader('source_fxaa'),format='rgba8',parameters=[[1,0,0,0]],
            inputs=[inp(0,'pass:tonemap')]))
        chain = dict(nativeLighting=False, workingResolution='render', passes=passes)
        write_json(project/'postprocess'/f'{name}.json', chain)
        if name == 'main':
            editor_chain = copy.deepcopy(chain)
            editor_chain['passes'][1]['shader'] = shader('source_scene_editor')
            write_json(project/'postprocess.json', editor_chain)


class Gltf:
    def __init__(self, path):
        self.path = path
        binary = None
        if path.suffix.lower() == '.glb':
            data = path.read_bytes()
            magic, version, length = struct.unpack_from('<III', data)
            assert magic == 0x46546c67 and version == 2 and length == len(data)
            cursor = 12
            while cursor < len(data):
                size, kind = struct.unpack_from('<II', data, cursor)
                chunk = data[cursor+8:cursor+8+size]
                if kind == 0x4e4f534a:
                    self.json = json.loads(chunk)
                elif kind == 0x004e4942:
                    binary = chunk
                cursor += 8 + size
        else:
            self.json = json.loads(path.read_text())
        self.buffers = []
        for buffer in self.json.get('buffers', []):
            uri = buffer.get('uri')
            if uri and uri.startswith('data:'):
                self.buffers.append(base64.b64decode(uri.split(',', 1)[1]))
            elif uri:
                self.buffers.append((path.parent / uri).read_bytes())
            else:
                self.buffers.append(binary)
        self.nodes = self.json.get('nodes', [])
        self.parents = {child: parent for parent, node in enumerate(self.nodes) for child in node.get('children', [])}
        self.world_cache = {}

    def world(self, index):
        if index not in self.world_cache:
            own = node_matrix(self.nodes[index])
            self.world_cache[index] = self.world(self.parents[index]) @ own if index in self.parents else own
        return self.world_cache[index]

    def accessor(self, index):
        a = self.json['accessors'][index]
        assert not a.get('sparse'), f'Sparse accessor requires explicit adapter: {self.path}'
        width = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}[a['type']]
        dtype = np.dtype({5120: 'i1', 5121: 'u1', 5122: '<i2', 5123: '<u2', 5125: '<u4', 5126: '<f4'}[a['componentType']])
        view = self.json['bufferViews'][a['bufferView']]
        stride = view.get('byteStride', dtype.itemsize * width)
        values = np.ndarray((a['count'], width), dtype=dtype,
            buffer=self.buffers[view['buffer']], offset=view.get('byteOffset', 0)+a.get('byteOffset', 0),
            strides=(stride, dtype.itemsize)).astype(np.float64)
        if a.get('normalized') and a['componentType'] != 5126:
            limits = np.iinfo(dtype)
            values /= limits.max
            if limits.min < 0:
                values = np.maximum(values, -1)
        return values

    def normalization(self):
        lo, hi = np.full(3, np.inf), np.full(3, -np.inf)
        active = set()
        def visit(index):
            if index in active:
                return
            active.add(index)
            for child in self.nodes[index].get('children', []):
                visit(child)
        if self.json.get('scenes'):
            for index in self.json['scenes'][self.json.get('scene', 0)].get('nodes', []):
                visit(index)
        else:
            active = set(range(len(self.nodes)))
        for index in sorted(active):
            node = self.nodes[index]
            if 'mesh' not in node:
                continue
            for primitive in self.json['meshes'][node['mesh']]['primitives']:
                if primitive.get('mode', 4) != 4 or 'POSITION' not in primitive['attributes']:
                    continue
                points = self.accessor(primitive['attributes']['POSITION'])
                skinned = bool(self.json.get('skins')) and all(k in primitive['attributes'] for k in ('JOINTS_0', 'WEIGHTS_0'))
                if not skinned:
                    points = (self.world(index) @ np.c_[points, np.ones(len(points))].T).T[:, :3]
                lo = np.minimum(lo, points.min(axis=0))
                hi = np.maximum(hi, points.max(axis=0))
        assert np.isfinite(lo).all() and np.isfinite(hi).all(), self.path
        center = (lo + hi) * .5
        extent = float((hi-lo).max())
        scale = 2.0 / extent if extent > 1e-6 else 1
        matrix = np.eye(4)
        matrix[:3, :3] *= scale
        matrix[:3, 3] = -center * scale
        return dict(rawMin=lo.tolist(), rawMax=hi.tolist(), center=center.tolist(), scale=scale,
                    matrix=matrix.flatten(order='F').tolist(), normalizedMin=((lo-center)*scale).tolist(),
                    normalizedMax=((hi-center)*scale).tolist())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference', type=Path, required=True, help='Checkout of the pinned MikanEngine-ohos reference revision')
    parser.add_argument('--project', type=Path, default=PROJECT)
    parser.add_argument('--shader-compiler', help='glslangValidator/glslang executable; otherwise searched on PATH')
    args = parser.parse_args()
    reference, project = args.reference.resolve(), args.project.resolve()
    raw = reference / 'ohos-project/entry/src/main/resources/rawfile'
    app = reference / 'ohos-project/entry/src/main/cpp/application'
    revision = subprocess.check_output(['git', '-C', str(reference), 'rev-parse', 'HEAD'], text=True).strip()
    scene_json = {name: json.loads((raw/'scenes'/f'{name}.json').read_text()) for name in SCENES}
    bake_source_ibl(reference, project)
    build_source_render(reference, project, scene_json)
    aliases = {'engine/models/Base Model/cube.glb': 'models/BaseModel/cube.glb',
               'animations/quaternius/AnimationLibrary_Standard.glb': 'models/Quaternius/AnimationLibrary_Standard.glb'}
    files, copied, normalization, gltf_cache = set(), [], {}, {}
    def require(source):
        source = aliases.get(source, source)
        p = (raw / source).resolve()
        assert p.is_relative_to(raw) and p.is_file(), f'Missing reference dependency: {source}'
        files.add(source)
        return logical_asset_path(source)
    def collect(value):
        if isinstance(value, dict):
            for key, item in value.items():
                if isinstance(item, str) and item and (key.endswith('Path') or key in ('uri',)):
                    if item.startswith(('models/', 'terrain/', 'engine/models/', 'animations/')):
                        require(item)
                else:
                    collect(item)
        elif isinstance(value, list):
            for item in value:
                collect(item)
    for data in scene_json.values():
        collect(data)
    for name in ['models/Quaternius/AnimationLibrary_Standard.glb', 'models/Sword/sword.glb',
                 'models/Pistol/pistol.glb', 'models/Chest/chest.glb', 'models/DamagedHelmet/glTF/DamagedHelmet.gltf']:
        require(name)
    # All external glTF buffers/images are selected transitively, not full models/.
    pending = list(files)
    for source in pending:
        if Path(source).suffix.lower() not in ('.glb', '.gltf'):
            continue
        model = Gltf(raw/source)
        gltf_cache[source] = model
        normalization[logical_asset_path(source)] = model.normalization()
        for entry in model.json.get('buffers', []) + model.json.get('images', []):
            uri = entry.get('uri', '')
            if uri and not uri.startswith('data:'):
                require(str((Path(source).parent/uri).as_posix()))
    for path in (raw/'skybox').glob('*'):
        if path.is_file():
            require(str(path.relative_to(raw)))
    for path in list(raw.glob('*.wav')) + list(raw.glob('*.mp3')) + list((raw/'audio').glob('*')):
        if path.is_file():
            require(str(path.relative_to(raw)))
    for path in (raw/'ui/actions').glob('*.png'):
        require(str(path.relative_to(raw)))
    require('SdfAtlas.png')
    require('WaterNormalMip.bin')
    require('BrdfLut.png')
    # Copy only selected dependencies. SdfAtlas has a project UI-specific path.
    for source in sorted(files):
        target = 'assets/ui/SdfAtlas.png' if source == 'SdfAtlas.png' else logical_asset_path(source)
        if source == 'WaterNormalMip.bin':
            target = 'assets/water/WaterNormalMip.bin'
        destination = project / target
        destination.parent.mkdir(parents=True, exist_ok=True)
        record = dict(source=source, path=target)
        if source == ACTOR_SOURCE:
            record['recoloredJointPrimitives'] = cook_actor(raw/source, destination)
            record['sourceSha256'] = sha(raw/source)
            record['sourceBytes'] = (raw/source).stat().st_size
            # Previous importer versions copied the unfiltered actor; prevent
            # accidentally shipping a second, unused runtime copy.
            (project / ('assets/' + ACTOR_SOURCE)).unlink(missing_ok=True)
        else:
            shutil.copy2(raw/source, destination)
            assert sha(raw/source) == sha(destination)
        record.update(bytes=destination.stat().st_size, sha256=sha(destination))
        copied.append(record)
    # License files belong beside the selected assets and in runtime notices.
    licenses = project/'licenses'
    licenses.mkdir(parents=True, exist_ok=True)
    for name, source in [('UPSTREAM-SDL-LICENSE.txt', reference/'LICENSE.txt'),
                         ('EZ-TREE-LICENSE.txt', reference/'third_party/ez-tree/LICENSE'),
                         ('EZ-TREE-TEXTURES.md', reference/'third_party/ez-tree/models/TEXTURE_LICENSE_NOTICE.md'),
                         ('PISTOL-LICENSE.txt', raw/'models/Pistol/LICENSE.txt'),
                         ('SWORD-LICENSE.txt', raw/'models/Sword/LICENSE.txt')]:
        shutil.copy2(source, licenses/name)
    for name in ['Pistol', 'Sword']:
        shutil.copy2(raw/f'models/{name}/SOURCE.json', licenses/(name.upper()+'-SOURCE.json'))
    notices = "# Reference resource provenance\n\nSource: https://github.com/ForgottenCyanKnight/MikanEngine-ohos\nCommit: {revision}\n\n- This published engine example copies selected resources from the same-author reference project. Its source and build are published at the project owner's request; that publication does not relicense the reference repository's complete media as SDL/Zlib or CC0.\n- Pistol and Sword are Quaternius assets with upstream CC0 notices retained.\n- Quaternius AnimationLibrary_Standard is retained from the same-author reference. The runtime GLB preserves every primitive and remaps the M_Joints joint-gap primitive to M_Main exactly as both source RHIs do; skin, bones, animation samples and binary geometry data are unchanged. The unmodified GLB remains in the reference checkout rather than duplicating it in the APK. The reference embeds no per-file license text for this GLB; source author/pack attribution is retained here, without claiming that its SDK/repository license governs the asset.\n- EZ-Tree code license and texture attribution are retained separately. Generated scene GLBs remain traceable to the reference commit.\n- The Chest GLB embeds attribution to Theo Kain, CC-BY-4.0, https://sketchfab.com/3d-models/old-roman-style-treasure-chest-animated-a4f29fc04137433e8eb5470ddb75d311 . Its embedded original attribution remains unmodified.\n- DamagedHelmet retains the Khronos sample model and textures. The retained glTF descriptor exactly matches Khronos blob `c61145a010f0571650a48daffd5fd3e99a80d9a6`. [DAMAGED_HELMET_SOURCE.md](DAMAGED_HELMET_SOURCE.md) preserves the official distinction and notices: ctxwing's rebuild/conversion is credited under CC BY 4.0, and theblueturtle_'s earlier model under CC BY-NC 4.0. Preserve both attributions and applicable conditions, including the noncommercial condition for material covered by CC BY-NC; this example does not grant commercial rights or claim that the engine's license overrides either notice.\n- Skybox, audio, action icons and terrain textures are retained from this reference with original hashes. Their individual notices are not present in the source tree.\n- The source SDF bitmap atlas is generated from simhei.ttf (tools/gen_sdf_font.py); no TTF is packaged here, and no open-font license is asserted for that source.\n- The original offline HTML laboratory is retained in `assets/html/`, including its two bundled three.js builds. The three.js MIT notice remains at `assets/html/vendor/three/LICENSE`; [HTML-LAB-SOURCE.json](HTML-LAB-SOURCE.json) records the original files and hashes.\n- Asset-specific sources and notices remain separate from the engine's software license. Missing individual notices are recorded above rather than replaced with an invented license or a blanket distribution grant. The example is published for learning and engine demonstration; downstream reuse must observe the applicable rights of each resource.\n".format(revision=revision)
    (licenses/'REFERENCE_ASSETS.md').write_text(notices)
    def remap_paths(value):
        if isinstance(value, dict):
            for key, item in list(value.items()):
                if isinstance(item, str) and item and key.endswith('Path'):
                    if item.startswith(('models/', 'terrain/', 'engine/models/', 'animations/')):
                        value[key] = logical_asset_path(aliases.get(item, item))
                else:
                    remap_paths(item)
        elif isinstance(value, list):
            for item in value:
                remap_paths(item)
    scene_index = {}
    for name, original in scene_json.items():
        source_copy = project/'assets/source-scenes'/f'{name}.source'
        source_copy.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(raw/'scenes'/f'{name}.json', source_copy)
        assert sha(source_copy) == sha(raw/'scenes'/f'{name}.json')
        # Reference snapshots contain the old logical asset paths. Their
        # contents are JSON, but must not be scanned as runtime scene documents
        # by Android's dependency collector.
        (project/'assets/source-scenes'/f'{name}.json').unlink(missing_ok=True)
        output = copy.deepcopy(original)
        output['game'] = GAME
        output['uiDocuments'] = ['ui/hud.ui.json']
        output['sourceReference'] = dict(repository='ForgottenCyanKnight/MikanEngine-ohos', commit=revision,
                                         scene='scenes/'+name+'.json')
        index, bodies, next_id = [], [], 60000
        workshop = original.get('gameplay', {}).get('workshop', {})
        kinematic_ids = {int(workshop[k]) for k in ('gateId', 'liftId') if k in workshop}
        kinematic_ids |= {m['entityId'] for m in workshop.get('movingPlatforms', [])}
        crate_ids = {workshop['crateId']} if 'crateId' in workshop else set()
        for entity in output['entities']:
            source = next(e for e in original['entities'] if e['id'] == entity['id'])
            source_id = source['id']
            original_name = source['name']['name']
            unique = f'{original_name} [{source_id}]'
            entity['name']['name'] = unique
            index.append(dict(sourceId=source_id, sourceName=original_name, name=unique, role='source'))
            if 'script' in entity:
                entity['script']['scriptName'] = ''
            if 'camera' in entity:
                # Explicitly select the project's water/tonemap chain. An
                # empty camera chain opts into the main engine's atmospheric
                # cloud pipeline, which this reference prototype does not use.
                entity['camera']['postProcessChain'] = 'postprocess/'+name+'.json'
            if 'skybox' in entity:
                entity['skybox']['textureName'] = 'ohos-prototype-skybox'
            if entity.get('light', {}).get('type') == 0:
                # The reference Vulkan model shader uses this fixed key light
                # rather than its legacy serialized intensity/rotation.
                toward_light = np.array([.45, 1, .55], dtype=float)
                toward_light /= np.linalg.norm(toward_light)
                forward = np.array([0, 0, -1], dtype=float)
                q = np.r_[1 + forward @ toward_light, np.cross(forward, toward_light)]
                q /= np.linalg.norm(q)
                entity['transform']['rotation'] = q.tolist()
                entity['light']['color'] = [1, .97, .92]
                entity['light']['intensity'] = 3
            transform = source.get('transform', {})
            position = np.array(transform.get('position', [0, 0, 0]), dtype=float)
            scale = np.array(transform.get('scale', [1, 1, 1]), dtype=float)
            w, x, y, z = transform.get('rotation', [1, 0, 0, 0])
            rotation = quat_matrix([x, y, z, w])
            logical_model = None
            if 'mesh' in entity:
                source_model = aliases.get(source['mesh']['modelPath'], source['mesh']['modelPath'])
                logical_model = logical_asset_path(source_model)
                info = normalization[logical_model]
                factor, center = info['scale'], np.array(info['center'])
                # Match OHOS model_loader's baked normalization; source layouts
                # retain original authored transforms in source-scenes/.
                entity['transform']['position'] = (position - rotation @ (scale * center * factor)).tolist()
                entity['transform']['scale'] = (scale * factor).tolist()
            entity.pop('collider', None)
            entity.pop('rigidBody', None)
            dynamic = bool(source.get('dynamicBody')) or source_id in crate_ids
            kinematic = source_id in kinematic_ids
            if dynamic or kinematic:
                if logical_model:
                    info = normalization[logical_model]
                    assert abs(info['scale']-1) < 1e-5 and np.linalg.norm(info['center']) < 1e-5, 'Moving normalized model needs split render/body adapter'
                entity['rigidBody'] = dict(type=1 if dynamic else 2, shapeType=0, size=[2, 2, 2], offset=[0, 0, 0],
                    mass=12 if dynamic else 0, restitution=0, useGravity=dynamic, isTrigger=False,
                    friction=.55, linearDamping=.4 if dynamic else .05, angularDamping=.05,
                    useOBB=False, syncWithModel=False, autoFitToModel=False)
                index[-1]['bodyType'] = 'dynamic' if dynamic else 'kinematic'
            elif 'mesh' in source:
                settings = copy.deepcopy(source.get('collider', source.get('rigidBody')))
                is_cube = aliases.get(source['mesh']['modelPath'], source['mesh']['modelPath']) == 'models/BaseModel/cube.glb'
                if settings is None and is_cube:
                    settings = dict(type=0, size=[2,2,2], offset=[0,0,0], syncWithModel=True, autoFitToModel=True)
                if settings and not settings.get('isTrigger') and settings.get('type', settings.get('shapeType',0)) == 0:
                    follows = settings.get('syncWithModel', True) or settings.get('autoFitToModel', False)
                    collider_scale = np.abs(scale) if follows else np.ones(3)
                    half = np.ones(3) if settings.get('autoFitToModel') else np.abs(settings.get('size',[2,2,2]))*.5
                    half *= collider_scale
                    center = position + rotation @ (np.array(settings.get('offset',[0,0,0]))*collider_scale)
                    if settings.get('useOBB',False):
                        orientation = transform.get('rotation',[1,0,0,0])
                    else:
                        half = np.abs(rotation) @ half
                        orientation = [1,0,0,0]
                    body_name = f'{original_name} collision [{source_id}]'
                    body = dict(id=next_id, name=dict(name=body_name),
                        transform=dict(position=center.tolist(),rotation=orientation,scale=[1,1,1]),
                        rigidBody=dict(type=0,shapeType=0,size=(half*2).tolist(),offset=[0,0,0],mass=0,restitution=0,
                                       friction=.2,linearDamping=.05,angularDamping=.05,
                                       useGravity=False,isTrigger=False,useOBB=False,syncWithModel=False,autoFitToModel=False))
                    assert np.isfinite(half).all() and np.min(half)>0
                    bodies.append(body)
                    index.append(dict(sourceId=source_id,name=body_name,entityId=next_id,role='source-static-box'))
                    next_id += 1
            remap_paths(entity)
        output['entities'].extend(bodies)
        # Water's rawfile extension becomes an actual editable world component.
        water = original.get('water', {})
        if water.get('enabled'):
            center = water.get('center',[0,0,0]);extents = water.get('halfExtents',[0,0,0]);size=water.get('size',128)
            output['entities'].append(dict(id=next_id,name=dict(name='Source water surface'),
                transform=dict(position=[center[0],water['height'],center[2]],rotation=[1,0,0,0],scale=[1,1,1]),
                water=dict(enabled=True,size=[2*extents[0] if extents[0]>0 else size,2*extents[2] if extents[2]>0 else size],
                           color=water.get('color',[.035,.18,.22]),roughness=water.get('roughness',.08))))
        write_json(project/'scenes'/f'{name}.json', output)
        scene_index[name] = dict(source='assets/source-scenes/'+name+'.source', scene='scenes/'+name+'.json',
                                sourceEntities=len(original['entities']),convertedEntities=len(output['entities']),entities=index)
    write_json(project/'assets/scene-index.json', scene_index)
    write_json(project/'assets/model-normalization.json', dict(sourceAlgorithm='model_loader.cpp recentre and normalize to max extent 2',
                  models=normalization,sourceToLogical={k:logical_asset_path(k) for k in gltf_cache}))
    actor_path = ACTOR_SOURCE
    actor = gltf_cache[actor_path]
    info = normalization[logical_asset_path(actor_path)]
    joints = actor.json.get('skins', [{}])[0].get('joints', [])
    bone_records = [dict(jointIndex=i,nodeIndex=n,name=actor.nodes[n].get('name',''),
                         parentNodeIndex=actor.parents.get(n),local=actor.nodes[n],
                         bindWorld=actor.world(n).flatten(order='F').tolist()) for i,n in enumerate(joints)]
    clips = []
    for i, animation in enumerate(actor.json.get('animations', [])):
        times = [actor.accessor(s['input'])[:,0] for s in animation.get('samplers', [])]
        clips.append(dict(index=i,name=animation.get('name',str(i)),duration=max(float(t.max())for t in times),
                          minimumTime=min(float(t.min())for t in times),channelCount=len(animation.get('channels',[]))))
    center = np.array(info['center'])
    actor_record = dict(modelPath=logical_asset_path(actor_path), sourceSha256=sha(raw/actor_path),
        runtimeSha256=sha(project/logical_asset_path(actor_path)), normalization=info,
        sourceSpawnMeaning='normalized render center; feetY = playerSpawn.y - .96',
        normalizedCenterToFeet=.96,rawModelTranslationAtFeet=(np.array([0,.96,0])-center*info['scale']).tolist(),
        rawModelUniformScale=info['scale'],animations=clips,bones=bone_records,
        rightHand=next((b for b in bone_records if b['name']=='DEF-hand.R'),None),
        hiddenSourceMaterials=[], sourceMaterialRemap={'M_Joints':'M_Main'},
        note='Runtime GLB preserves all geometry and recolors M_Joints to M_Main, matching both source RHIs. Original GLB is retained in the reference checkout.')
    write_json(project/'assets/actor.json', actor_record)
    derived_paths = [project/'assets/water/source-normal-atlas.png',project/'assets/water/source-normal-atlas.json']
    derived_paths += sorted((project/'assets/skybox/ibl').glob('*'))
    derived_paths += sorted((project/'postprocess').glob('*.json'))
    derived_paths += sorted((project/'shaders/glsl').glob('*'))
    derived = [dict(path=str(path.relative_to(project)),bytes=path.stat().st_size,sha256=sha(path)) for path in derived_paths if path.is_file()]
    write_json(project/'assets/import-report.json', dict(repository='https://github.com/ForgottenCyanKnight/MikanEngine-ohos',
        commit=revision,files=copied,totalBytes=sum(f['bytes']for f in copied),scenes=scene_index,
        derivedFiles=derived,derivedBytes=sum(f['bytes']for f in derived),
        sourceScenesByteEquivalent=True,staticCollision='separate exact source world AABB/OBB bodies',
        limits=['Source assets copied without global relicensing','Source Playground/OHOS platform/rendering code is not copied into runtime',
                'Normalized render TRS differs from authored TRS by source loader normalization, original layouts retained under source-scenes']))
    compiler = args.shader_compiler or shutil.which('glslangValidator') or shutil.which('glslang')
    if compiler:
        destination = project/'shaders/spv'
        destination.mkdir(parents=True,exist_ok=True)
        for source in sorted((project/'shaders/glsl').glob('*.frag')):
            subprocess.run([str(compiler),'-V','--target-env','vulkan1.0','-I'+str(project/'shaders/glsl'),
                            str(source),'-o',str(destination/(source.name+'.spv'))],check=True,stdout=subprocess.DEVNULL)
    print(json.dumps(dict(commit=revision,scenes=len(scene_index),assets=len(copied),bytes=sum(f['bytes']for f in copied),
                          derivedBytes=sum(f['bytes']for f in derived),shadersCompiled=bool(compiler),
                          clips=len(clips),bones=len(bone_records),actorScale=info['scale'],actorTranslation=actor_record['rawModelTranslationAtFeet'])))


if __name__ == '__main__':
    main()
