// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef CRK_RGB_COMPUTE_SHADER_H
#define CRK_RGB_COMPUTE_SHADER_H

namespace crk {

// Exact GPU twin of cluster-render's scalar 4x4 RGB block packer. The input
// is the raw Y | U V atlas, packed four little-endian bytes per uint. Each
// output uvec2 is the eight bytes of one block in row-major block order.
static const char *const kRgbShader = R"(#version 310 es
precision highp int;
precision highp float;
layout(local_size_x=64) in;
layout(std430,binding=0) readonly buffer Input { uint words[]; };
layout(std430,binding=1) writeonly buffer Output { uvec2 blocks[]; };
// The high bit is free for every valid ID. Return the exact-change result in
// it so fused detection keeps the ES 3.1 minimum of three SSBO bindings.
layout(std430,binding=2) buffer Ids { uint ids[]; };
uniform highp sampler2D dmaAtlas;
uniform uint width;
uniform uint height;
uniform uint count;
uniform uint sparse;
uniform uint detectChanges;
uniform uint dmaInput;

uint byteAt(uint offset) {
    if (dmaInput!=0u) {
        uint pixel=offset>>2u;
        vec4 rgba=texelFetch(dmaAtlas,ivec2(int(pixel%480u),int(pixel/480u)),0);
        uint component=offset&3u;
        float value=component==0u ? rgba.r : component==1u ? rgba.g : component==2u ? rgba.b : rgba.a;
        return uint(value*255.0+0.5);
    }
    return (words[offset >> 2u] >> ((offset & 3u) * 8u)) & 255u;
}

uint referenceByteAt(uint offset) {
    uint base=width*height*3u/2u;
    offset+=base;
    return (words[offset >> 2u] >> ((offset & 3u) * 8u)) & 255u;
}

bool sourceChanged(uint bx,uint by) {
    uint x0=bx*4u, y0=by*4u;
    for (uint y=y0;y<y0+4u;++y)
        for (uint x=x0;x<x0+4u;++x) {
            uint at=y*width+x;
            if (byteAt(at)!=referenceByteAt(at)) return true;
        }
    // rgbAt() reads the two chroma samples covering the four pixels plus
    // the preceding/following filter row and the next horizontal sample.
    uint cw=width>>1u, ch=height>>1u, uv=width*height;
    uint row=by*2u, first=row!=0u ? row-1u : 0u;
    uint last=min(row+2u,ch-1u);
    uint firstX=bx*2u, lastX=min(firstX+2u,cw-1u);
    for (uint y=first;y<=last;++y)
        for (uint x=firstX;x<=lastX;++x) {
            uint u=uv+y*width+x, v=u+cw;
            if (byteAt(u)!=referenceByteAt(u) || byteAt(v)!=referenceByteAt(v)) return true;
        }
    return false;
}

int clampByte(int v) {
    return clamp(v, 0, 255);
}

ivec3 rgbAt(uint x, uint y) {
    uint cw=width >> 1u, ch=height >> 1u;
    uint k=y >> 1u;
    uint other=(y & 1u)!=0u ? min(k+1u,ch-1u) : (k!=0u ? k-1u : 0u);
    uint j=x >> 1u, next=min(j+1u,cw-1u);
    uint uv=width*height;
    uint u0=byteAt(uv+k*width+j), u1=byteAt(uv+other*width+j);
    uint v0=byteAt(uv+k*width+cw+j), v1=byteAt(uv+other*width+cw+j);
    int cu=int(3u*u0+u1), cv=int(3u*v0+v1);
    int u, v;
    if ((x & 1u)==0u) {
        u=cu+cu-1024;
        v=cv+cv-1024;
    } else {
        uint un0=byteAt(uv+k*width+next), un1=byteAt(uv+other*width+next);
        uint vn0=byteAt(uv+k*width+cw+next), vn1=byteAt(uv+other*width+cw+next);
        u=cu+int(3u*un0+un1)-1024;
        v=cv+int(3u*vn0+vn1)-1024;
    }
    int yy=int(byteAt(y*width+x));
    return ivec3(clampByte(yy+((11485*v+32768)>>16)),
                 clampByte(yy+((-2819*u-5850*v+32768)>>16)),
                 clampByte(yy+((14516*u+32768)>>16)));
}

uint to565(ivec3 c) {
    uint r=uint((c.r*62+255)/510);
    uint g=uint((c.g*126+255)/510);
    uint b=uint((c.b*62+255)/510);
    return (r<<11u)|(g<<5u)|b;
}

ivec3 from565(uint q) {
    return ivec3(int(((q>>11u)*255u+15u)/31u),
                 int((((q>>5u)&63u)*255u+31u)/63u),
                 int(((q&31u)*255u+15u)/31u));
}

int dot3i(ivec3 a, ivec3 b) {
    return a.r*b.r+a.g*b.g+a.b*b.b;
}

void makeCounts(ivec3 p[16],uint q0,uint q1,out int cnt[16]) {
    ivec3 e0=from565(q0), e1=from565(q1), d=e0-e1;
    int dd=dot3i(d,d);
    if (dd<=0) {
        for (int i=0;i<16;++i) cnt[i]=3;
        return;
    }
    int k=dot3i(e1,d);
    for (int i=0;i<16;++i) {
        int n=dot3i(p[i],d)-k;
        cnt[i]=int(6*n>dd)+int(2*n>dd)+int(6*n>5*dd);
    }
}

int quantizeEndpoint(int num,int maximum,int det) {
    if (num<=0) return 0;
    int v=(2*maximum*num+255*det)/(510*det);
    return min(v,maximum);
}

void main() {
    uint bw=width >> 2u;
    uint outId=gl_GlobalInvocationID.x;
    if (outId>=count) return;
    uint id=sparse!=0u ? ids[outId] : outId;
    uint bx=id%bw, by=id/bw;
    if (detectChanges!=0u) {
        bool changed=sourceChanged(bx,by);
        ids[outId]=id|(changed ? 0x80000000u : 0u);
        if (!changed) return;
    }
    ivec3 p[16];
    ivec3 sum=ivec3(0);
    int lo=0, hi=0, llo=1<<30, lhi=-1;
    for (int i=0;i<16;++i) {
        uint x=bx*4u+uint(i&3), y=by*4u+uint(i>>2);
        p[i]=rgbAt(x,y);
        int l=77*p[i].r+150*p[i].g+29*p[i].b;
        if (l<llo) { llo=l; lo=i; }
        if (l>lhi) { lhi=l; hi=i; }
        sum+=p[i];
    }
    uint q0=to565(p[hi]), q1=to565(p[lo]);
    if (q0==q1) {
        blocks[outId]=uvec2(q0|(q1<<16u),0u);
        return;
    }
    int cnt[16];
    makeCounts(p,q0,q1,cnt);
    int s1=0, s2=0;
    ivec3 weighted=ivec3(0);
    for (int i=0;i<16;++i) {
        int a=cnt[i];
        s1+=a;
        s2+=a*a;
        weighted+=a*p[i];
    }
    int A=s2, B=144-6*s1+s2, C=3*s1-s2;
    int det=A*B-C*C;
    if (det!=0) {
        ivec3 Q=3*sum-weighted;
        ivec3 n0=3*(B*weighted-C*Q);
        ivec3 n1=3*(A*Q-C*weighted);
        q0=uint(quantizeEndpoint(n0.r,31,det)<<11 |
                quantizeEndpoint(n0.g,63,det)<<5 |
                quantizeEndpoint(n0.b,31,det));
        q1=uint(quantizeEndpoint(n1.r,31,det)<<11 |
                quantizeEndpoint(n1.g,63,det)<<5 |
                quantizeEndpoint(n1.b,31,det));
        makeCounts(p,q0,q1,cnt);
    }
    const uint selector[4]=uint[4](1u,3u,2u,0u);
    uint codes=0u;
    for (uint i=0u;i<16u;++i)
        codes|=selector[cnt[i]]<<(2u*i);
    blocks[outId]=uvec2(q0|(q1<<16u),codes);
}
)";

} // namespace crk
#endif
