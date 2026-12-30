// Stored in the library by CMake. Shader model 5.0, no application data.
cbuffer View : register(b0) {
    float4 view;             // Width, height, radius in pixels, compression.
    float4 east;
    float4 north;
    float4 focus;
    float4 differences;
    float4 sun;
    float4 sky;
    float4 rim;
    float4 light;            // Surface shading, atmosphere, palette, unused.
    float4 ring;             // Inner/outer radii, opacity and shadow.
    float4 axis;
    float4 dust;
    int4 origin[6];          // High precision projected center per face.
    float4 mixLayer;         // Opacity, live weight, sprite target offset.
    uint4 windows[6];        // Lower XY, spans (16+16), base and level (24+8).
};
Texture2D<uint> atlas : register(t0);
Texture2D<float4> ink : register(t1);
Texture2DArray<uint> pages : register(t2);
StructuredBuffer<uint2> nodes : register(t3);
Texture2D<float4> canvas : register(t4);
Texture2D<float4> bakedLayer : register(t5);
Texture2D<float4> liveLayer : register(t6);
SamplerState linearLayers : register(s0);

struct PatchVertex {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float facing : SV_ClipDistance0;
};
PatchVertex layer_vs(float2 pos : POSITION,float2 uv : TEXCOORD0,float facing : TEXCOORD1) {
    PatchVertex o;
    o.position = float4(pos/view.xy*float2(2,-2)+float2(-1,1),0,1);
    o.uv = uv;
    o.facing = facing;
    return o;
}
float4 layer_ps(PatchVertex v) : SV_Target {
    float4 color = bakedLayer.Sample(linearLayers,v.uv);
    [branch] if (mixLayer.y>0)
        color = lerp(color,liveLayer.Load(int3(int2(v.position.xy),0)),mixLayer.y);
    return color * mixLayer.x;
}

struct Quad {
    float4 rect : RECT;
    uint4 source : SOURCE;
    uint bank : BANK;
    float opacity : ALPHA;
    uint2 lower : MIPPOS;
    float blendWeight : MIPWEIGHT;
};
struct Fragment {
    float4 position : SV_Position;
    nointerpolation float2 coord : TEXCOORD0;
    nointerpolation uint4 source : TEXCOORD1;
    nointerpolation uint bank : TEXCOORD2;
    nointerpolation float opacity : TEXCOORD3;
    nointerpolation float2 footprint : TEXCOORD4;
    nointerpolation uint2 lower : TEXCOORD5;
    nointerpolation float blendWeight : TEXCOORD6;
};
Fragment sprite_vs(Quad q, uint id : SV_VertexID, uint instance : SV_InstanceID) {
    const float2 corners[6] = { float2(0,0),float2(1,0),float2(0,1),
                                 float2(0,1),float2(1,0),float2(1,1) };
    float2 uv = corners[id];
    // Cover exactly the pixel centres in [min,max). D3D's rasterizer
    // quantizes projected vertices to subpixels. A shifted viewport can
    // otherwise round a boundary near n+.5 to a different side. Only
    // quantize coverage: texture sampling keeps its full fractional rect.
    precise float2 edge = q.rect.xy + uv*q.rect.zw;
    float2 pos = ceil(edge - .5);
    Fragment o;
    o.position = float4(pos/view.xy*float2(2,-2)+float2(-1,1),instance/4194304.,1);
    o.coord = q.rect.xy;
    o.source = q.source;
    o.bank = q.bank;
    o.opacity = q.opacity;
    o.footprint = q.source.zw/q.rect.zw;
    o.lower = q.lower;
    o.blendWeight = q.blendWeight;
    return o;
}
// Match the CPU picker and keep texels invariant under scrolled updates.
// Interpolated UVs can fall on opposite sides of the same integer seam
// when a full layer and a dirty rectangle use different viewport origins.
float2 spriteCoord(Fragment f) {
    precise float2 offset = f.position.xy + mixLayer.zw - f.coord;
    return offset * f.footprint;
}
float4 sampleInk(Fragment f, float2 delta) {
    int2 local = clamp(int2(floor(f.coord+delta)),int2(0,0),int2(f.source.zw)-1);
    uint c = atlas.Load(int3(int2(f.source.xy)+local,0));
    if (c == 255) return 0;
    float4 color = ink.Load(int3(c,f.bank,0));
    color.rgb *= color.a;
    return color;
}
float4 overlay_ps(Fragment f) : SV_Target {
    f.coord = spriteCoord(f);
    int2 local = clamp(int2(floor(f.coord)),int2(0,0),int2(f.source.zw)-1);
    float4 color = canvas.Load(int3(int2(f.source.xy)+local,0));
    color.rgb *= color.a;
    return color*f.opacity;
}
float4 cutout_ps(Fragment f) : SV_Target {
    f.coord = spriteCoord(f);
    int2 local = clamp(int2(floor(f.coord)),int2(0,0),int2(f.source.zw)-1);
    uint c = atlas.Load(int3(int2(f.source.xy)+local,0));
    if (c == 255) discard;
    return ink.Load(int3(c,f.bank,0));
}
float4 filteredInk(Fragment f) {
    // Exact texel footprints for integer upscales. A four-tap box makes
    // sub-native transitions less sensitive to half-texel alignment.
    if (max(f.footprint.x,f.footprint.y) <= 1.001)
        return sampleInk(f,0);
    float2 d = .25 * f.footprint;
    return (sampleInk(f,d)+sampleInk(f,-d)+sampleInk(f,float2(d.x,-d.y))+
        sampleInk(f,float2(-d.x,d.y)))*.25;
}
float4 sprite_ps(Fragment f) : SV_Target {
    f.coord = spriteCoord(f);
    float4 color = filteredInk(f);
    [branch] if (f.blendWeight > 0) {
        uint2 size = (f.source.zw + 1u) >> 1u;
        float2 ratio = float2(size) / float2(f.source.zw);
        f.coord *= ratio;
        f.footprint *= ratio;
        f.source = uint4(f.lower, size);
        // Mix premultiplied samples before compositing against the scene.
        // Two alpha-blended quads would double-count their overlap.
        color = lerp(color, filteredInk(f), f.blendWeight);
    }
    return color * f.opacity;
}

// Only in this shader, east and north contain screen-space cutaway
// parameters. Match Cutaway::opacity, including square pixel blocks.
float4 cutaway_ps(Fragment f) : SV_Target {
    precise float2 relative = (f.position.xy - east.xy) * east.w;
    precise float2 d = (floor(relative) + .5) * east.z;
    precise float t = saturate((dot(d,d) - north.x) * north.y);
    float a = north.z + (1. - north.z) * (t * t * (3. - 2. * t));
    return sprite_ps(f) * a;
}

float4 sphere_vs(uint id : SV_VertexID) : SV_Position {
    float2 pos = float2((id << 1) & 2, id & 2);
    return float4(pos*float2(2,-2)+float2(-1,1),0,1);
}
uint faceIndex(float3 p, float3 tangent, float depth) {
    if (depth > .95) {
        // Compare the major components without losing a sub-metre
        // displacement to float rounding on a face edge or cube corner.
        float3 offset = sign(focus.xyz)*tangent;
        float3 test = differences.xyz*depth + (offset.xxy-offset.yzz);
        if (test.x >= 0 && test.y >= 0) return p.x >= 0 ? 0 : 1;
        if (test.z >= 0) return p.y >= 0 ? 2 : 3;
        return p.z >= 0 ? 4 : 5;
    }
    float3 a = abs(p);
    if (a.x >= a.y && a.x >= a.z) return p.x >= 0 ? 0 : 1;
    if (a.y >= a.z) return p.y >= 0 ? 2 : 3;
    return p.z >= 0 ? 4 : 5;
}
float3 faceFrame(float3 p, uint face) {
    if (face == 0) return float3(-p.z, p.y, p.x);
    if (face == 1) return float3( p.z, p.y,-p.x);
    if (face == 2) return float3( p.x,-p.z, p.y);
    if (face == 3) return float3( p.x, p.z,-p.y);
    if (face == 4) return p;
    return float3(-p.x,p.y,-p.z);
}
uint2 fixedUV(float3 ray, float3 tangent, uint face) {
    const float halfRange = 134217728.0;
    float3 q = faceFrame(ray,face);
    int2 result;
    if (origin[face].z) {
        // Evaluate the small delta around a CPU-computed fixed-point
        // origin instead of subtracting nearly equal earth-scale floats.
        float3 f = faceFrame(focus.xyz,face);
        float3 d = faceFrame(tangent,face);
        float2 off = (d.xy - d.z*(f.xy/f.z))/q.z;
        result = origin[face].xy + int2(round(off*halfRange));
    } else {
        result = int2((q.xy/q.z+1)*halfRange);
    }
    return uint2(clamp(result,0,268435455));
}
// The view ray and light ray intersect the same plane in world space.
// Ring bands are radial material detail. No screen-space ellipse or mask.
float band(float t, float feather) {
    float rise = smoothstep(0,feather*2+.055,t);
    float fall = 1-smoothstep(.94-feather,1,t);
    float gap = smoothstep(.665-feather,.68+feather,t) *
                (1-smoothstep(.71-feather,.725+feather,t));
    float inner = .17+.68*smoothstep(.14,.31,t);
    float outer = 1-.35*smoothstep(.77,.85,t);
    float fine = .82+.11*cos(158*t)+.07*cos(407*t+1.6);
    float cuts = abs(t-.41)<.009 || abs(t-.84)<.014 ? .45 : 1;
    float bright = abs(t-.31)<.01 || abs(t-.64)<.014 || abs(t-.957)<.012 ? .22 : 0;
    return saturate(rise*fall*(1-.95*gap)*inner*outer*
        lerp(fine*cuts,.81,saturate(feather*25))+bright);
}
float ring_shadow(float3 ray) {
    float s=dot(sun.xyz,axis.xyz);
    if (abs(s)<.0001) return 1;
    float t=-dot(ray,axis.xyz)/s;
    if (t<=0) return 1;
    float d=length(ray+t*sun.xyz);
    if (d<=ring.x || d>=ring.y) return 1;
    return 1-ring.z*ring.w*band((d-ring.x)/(ring.y-ring.x),.014);
}
float3 over_ring(float3 base,float3 tangent,float r2,float depth) {
    if (ring.z<=0 || r2>ring.y*ring.y) return base;
    float s=dot(focus.xyz,axis.xyz);
    if (abs(s)<.00001) return base;
    float z=-dot(tangent,axis.xyz)/s;
    if (r2<=1 && z<=depth) return base;
    float d=sqrt(r2+z*z);
    if (d<ring.x || d>ring.y) return base;
    float3 hit=tangent+focus.xyz*z;
    float along=dot(hit,sun.xyz);
    float miss=dot(hit,hit)-along*along;
    float lit=along>=0?1:smoothstep(.93,1.08,miss);
    float t=(d-ring.x)/(ring.y-ring.x);
    float dx=1/max(1,view.z*(ring.y-ring.x));
    float alpha=ring.z*band(t,dx)*smoothstep(0,.025,abs(s));
    float3 tone=lerp(dust.rgb*float3(.64,.72,.96),dust.rgb*1.2,
                    .38+.48*t+.14*cos(t*28));
    tone=lerp(tone*float3(.24,.31,.51),tone,lit);
    return lerp(base,tone,saturate(alpha*(1.12-.25*abs(s))));
}
uint surfaceIndex(uint slot, uint2 texel) {
    uint2 quadrant = uint2(slot,slot>>1) & 1u;
    return pages.Load(int4(texel+(quadrant<<6),slot>>2,0));
}
float4 sphere_color(float4 pos, bool localWindow) {
    float2 xy = (pos.xy-view.xy*.5)/view.z;
    xy.y = -xy.y/view.w;
    float r2 = dot(xy,xy);
    float3 tangent = east.xyz*xy.x + north.xyz*xy.y;
    if (r2 > 1) {
        float haze = pow(saturate(1-(sqrt(r2)-1)*11),4)*light.y;
        uint2 cell = uint2(pos.xy/2);
        uint hash = cell.x*1597334677u ^ cell.y*3812015801u;
        hash = (hash^(hash>>16))*2246822519u;
        float sparkle = (hash>>22) == 1023 ? ((hash>>10)&255)/340. : 0;
        float3 base=lerp(sky.rgb+sparkle*light.y,rim.rgb,haze*.72);
        return float4(over_ring(base,tangent,r2,0),1);
    }
    float depth = sqrt(saturate(1-r2));
    float3 ray = focus.xyz*depth + tangent;
    uint face = faceIndex(ray,tangent,depth);
    uint2 uv = fixedUV(ray,tangent,face);
    uint start = face;
    uint level = 0;
    if (localWindow) {
        uint4 region = windows[face];
        level = region.w >> 24;
        uint2 size = uint2(region.z & 65535u,region.z >> 16);
        uint2 cell = (uv >> (28-level))-region.xy;
        // Coordinates below either lower bound underflow to a large
        // unsigned value and fail the same range test as the upper edge.
        if (any(cell>=size)) return float4(1,0,1,1);
        start = (region.w & 0xffffffu) + cell.y*size.x + cell.x;
    }
    uint2 node = nodes[start];
    [loop] while (node.y == 0xffffffffu && node.x && level < 22) {
        uint2 quadrant = (uv >> (27-level)) & 1;
        node = nodes[node.x + quadrant.x + 2*quadrant.y];
        ++level;
    }
    if (node.y == 0xffffffffu) return float4(1,0,1,1); // Diagnostic hole.
    // A delayed child inherits precisely its own quadrant of the parent.
    // The UVs are still global 28-bit face coordinates at this point.
    level -= (node.y >> 30) & 1u;
    uint2 texel = (uv >> (22-level)) & 63;
    // Two 13-bit page slots. A leaf stores its blend weight in node.x.
    // Both levels use nearest indexed texels. Sprite sampling is separate.
    uint color = surfaceIndex(node.y & 8191u,texel);
    float3 material = ink.Load(int3(color,(uint)light.z,0)).rgb;
    uint parentWeight = node.x;
    [branch] if (parentWeight) {
        uint2 parentUV = (uv >> (23-level)) & 63;
        uint parent = surfaceIndex((node.y >> 13) & 8191u,parentUV);
        float3 coarse = ink.Load(int3(parent,(uint)light.z,0)).rgb;
        material = lerp(material,coarse,parentWeight/255.);
    }
    float daylight = saturate(.30+.8*dot(ray,sun.xyz));
    float3 night = material*float3(.11,.17,.37) + sky.rgb*.18;
    material = lerp(material,lerp(night,material,daylight),light.x);
    if (ring.z>0) material*=ring_shadow(ray);
    float limb = pow(1-depth,3)*light.y;
    return float4(over_ring(lerp(material,rim.rgb,limb*.89),tangent,r2,depth),1);
}
float4 sphere_ps(float4 pos : SV_Position) : SV_Target {
    return sphere_color(pos,true);
}
float4 root_ps(float4 pos : SV_Position) : SV_Target {
    return sphere_color(pos,false);
}
