#version 450
// Volumetric smoke/fire ray marcher. Draw as a full-screen triangle, premultiplied-alpha
// blend ONE / ONE_MINUS_SRC_ALPHA into the scene HDR target. Host supplies inverse VP and
// world-space volume bounds. State channels: density, temperature, unburned fuel, soot.
layout(origin_upper_left) in vec4 gl_FragCoord;
layout(set=1,binding=0) uniform sampler3D uVelocity;
layout(set=1,binding=1) uniform sampler3D uState;
layout(set=1,binding=2,std140) uniform RenderParams {
    mat4 inverseViewProjection;
    vec4 cameraWorld;
    vec4 domainMin;
    vec4 domainSize;
    vec4 lightPositionIntensity;
    vec4 lightColor;
    vec4 ambientAndAnisotropy;
    vec4 viewportAndDensity;
    ivec4 qualityAndFrame; // max ray samples, frame index, reserved, reserved
} rp;
layout(location=0) out vec4 outColor;
float hash12(vec2 p){ vec3 p3=fract(vec3(p.xyx)*0.1031); p3+=dot(p3,p3.yzx+33.33); return fract((p3.x+p3.y)*p3.z); }
vec2 hitBox(vec3 ro,vec3 rd,vec3 lo,vec3 hi){
    vec3 inv=1.0/rd; vec3 a=(lo-ro)*inv,b=(hi-ro)*inv;
    vec3 mn=min(a,b),mx=max(a,b);
    return vec2(max(max(mn.x,mn.y),mn.z),min(min(mx.x,mx.y),mx.z));
}
float hg(float cosTheta,float g){ float g2=g*g; return (1.0-g2)/(12.5663706*pow(max(1.0+g2-2.0*g*cosTheta,1e-3),1.5)); }
float densityAt(vec3 uv){
    vec4 s=textureLod(uState,clamp(uv,vec3(0.001),vec3(0.999)),0.0);
    return max(0.0,s.x*0.72+s.w*0.5);
}
float lightTransmittance(vec3 uv,vec3 lightDir,vec3 cellUv){
    float optical=0.0;
    for(int i=1;i<=4;++i){ vec3 q=uv+lightDir*cellUv*(float(i)*2.0); if(any(lessThan(q,vec3(0.0)))||any(greaterThan(q,vec3(1.0)))) break; optical+=densityAt(q)*0.11; }
    return exp(-min(optical,8.0));
}
void main(){
    vec2 screen=gl_FragCoord.xy/max(rp.viewportAndDensity.xy,vec2(1.0));
    vec2 ndc=screen*2.0-1.0;
    vec4 nearH=rp.inverseViewProjection*vec4(ndc,0.0,1.0);
    vec4 farH=rp.inverseViewProjection*vec4(ndc,1.0,1.0);
    vec3 ro=rp.cameraWorld.xyz;
    vec3 rd=normalize(farH.xyz/max(abs(farH.w),1e-6)-nearH.xyz/max(abs(nearH.w),1e-6));
    vec3 lo=rp.domainMin.xyz, hi=lo+rp.domainSize.xyz;
    vec2 ray=hitBox(ro,rd,lo,hi);
    float begin=max(ray.x,0.0), end=ray.y;
    if(end<=begin){ outColor=vec4(0.0); return; }
    float gridN=max(rp.viewportAndDensity.z,64.0);
    vec3 cellUv=vec3(1.0/gridN);
    // The true grid resolution is passed in viewportAndDensity.z; use an isotropic march
    // in world space with a jittered start to hide banding.
    float minCell=min(rp.domainSize.x,min(rp.domainSize.y,rp.domainSize.z))/gridN;
    float maxSteps=float(clamp(rp.qualityAndFrame.x,48,384));
    float ds=max(minCell*0.62,(end-begin)/maxSteps);
    float jitter=hash12(gl_FragCoord.xy+float(rp.qualityAndFrame.y)*17.0);
    float t=begin+jitter*ds;
    vec3 radiance=vec3(0.0); float trans=1.0;
    vec3 lightDir=normalize(rp.lightPositionIntensity.xyz);
    float phase=hg(dot(rd,lightDir),clamp(rp.ambientAndAnisotropy.y,-0.2,0.85));
    for(int i=0;i<384;++i){
        if(t>=end||trans<0.015||float(i)>=maxSteps) break;
        vec3 world=ro+rd*t, uv=(world-lo)/rp.domainSize.xyz;
        vec3 flow=textureLod(uVelocity,uv,0.0).xyz;
        vec3 refractedUv=clamp(uv-flow*(0.00035/max(gridN,1.0)),vec3(0.001),vec3(0.999));
        vec4 s=textureLod(uState,refractedUv,0.0);
        float smoke=max(s.x,0.0), heat=max(s.y,0.0), soot=max(s.w,0.0);
        float rho=smoke*0.78+soot*0.52;
        if(rho>0.001||heat>0.012){
            vec3 grad=vec3(densityAt(uv+vec3(cellUv.x,0,0))-densityAt(uv-vec3(cellUv.x,0,0)),
                           densityAt(uv+vec3(0,cellUv.y,0))-densityAt(uv-vec3(0,cellUv.y,0)),
                           densityAt(uv+vec3(0,0,cellUv.z))-densityAt(uv-vec3(0,0,cellUv.z)));
            vec3 nrm=normalize(-grad+vec3(1e-5));
            float shadow=lightTransmittance(uv,lightDir,cellUv);
            vec3 lit=vec3(max(rp.ambientAndAnisotropy.x,0.0))+
                     rp.lightColor.rgb*max(rp.lightPositionIntensity.w,0.0)*
                     max(dot(nrm,lightDir),0.0)*shadow*phase*4.0;
            vec3 smokeColor=mix(vec3(0.19,0.205,0.22),vec3(0.12,0.095,0.075),clamp(soot,0.0,1.0));
            float extinction=rho*rp.viewportAndDensity.w;
            float alpha=1.0-exp(-extinction*ds);
            vec3 emission=vec3(1.0,0.31,0.075)*(pow(clamp(heat,0.0,2.0),2.2)*7.0+max(s.z,0.0)*0.5);
            vec3 source=smokeColor*lit*extinction+emission;
            radiance+=trans*source*ds;
            trans*=1.0-alpha;
        }
        t+=ds;
    }
    outColor=vec4(radiance,1.0-trans);
}
