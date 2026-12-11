Texture2D<float> yPlane : register(t0);
Texture2D<float2> uvPlane : register(t1);
Texture2D<float> firstY : register(t2);
Texture2D<float2> firstUV : register(t3);
SamplerState linearClamp : register(s0);
cbuffer Frame : register(b0) {
    float2 crop; uint rotation; float fade;
    float2 texel; float sharpen; uint fullRange;
    float kr; float kb; float2 unused;
};
struct Vertex { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
Vertex vs(uint id : SV_VertexID) {
    Vertex v;
    v.uv=float2((id<<1)&2,id&2);
    v.position=float4(v.uv*float2(2,-2)+float2(-1,1),0,1);
    return v;
}
float3 rgb(float y,float2 uv) {
    y = fullRange ? y : (y-16.0/255.0)*(255.0/219.0);
    uv = (uv-128.0/255.0)*(fullRange ? 1.0 : 255.0/224.0);
    float r = y+2*(1-kr)*uv.y;
    float b = y+2*(1-kb)*uv.x;
    return float3(r,(y-kr*r-kb*b)/(1-kr-kb),b);
}
float4 ps(Vertex input) : SV_TARGET {
    float2 p=(input.uv-.5)*crop+.5;
    if(rotation==1)p=float2(p.y,1-p.x);
    else if(rotation==2)p=1-p;
    else if(rotation==3)p=float2(1-p.y,p.x);
    float y=yPlane.Sample(linearClamp,p);
    float3 color=rgb(y,uvPlane.Sample(linearClamp,p));
    if(sharpen>0) {
        float average=(yPlane.Sample(linearClamp,p+float2(texel.x,0))+yPlane.Sample(linearClamp,p-float2(texel.x,0))+
                       yPlane.Sample(linearClamp,p+float2(0,texel.y))+yPlane.Sample(linearClamp,p-float2(0,texel.y)))*.25;
        color+=sharpen*clamp(y-average,-.12,.12);
    }
    if(fade>0) color=lerp(saturate(color),rgb(firstY.Sample(linearClamp,p),firstUV.Sample(linearClamp,p)),fade);
    return float4(color,1);
}
