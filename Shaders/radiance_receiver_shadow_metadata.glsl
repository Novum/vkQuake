#ifndef RC_RECEIVER_SHADOW_METADATA_GLSL
#define RC_RECEIVER_SHADOW_METADATA_GLSL
/* Small per-invocation export state. Selection never performs a scene query;
 * its centre bit comes from the already evaluated positive hard RGB. */
uint rcShadowSource,rcShadowCenter;
float rcShadowBest,rcShadowSecond;
bool rcShadowHidden; /* every ray to the selected light is known blocked */
vec3 rcShadowThrough; /* the selected light's centre visibility (rcShadowLast) */
void RC_ReceiverShadowReset()
{
    rcShadowSource=0u; rcShadowCenter=0u; rcShadowBest=0.0; rcShadowSecond=0.0; rcShadowHidden=false;
    rcShadowThrough=vec3(0);
}
/* RC_LIGHT_LOOP_V2: unshadowed must equal RC_EvaluateUnshadowedLight's result;
 * RC_LightValue provides it without evaluating the light twice. */
void RC_ReceiverShadowSelectScored(uint index,RCLight light,vec3 unshadowed,vec3 hardRGB,bool hidden)
{
    if(rcLighting.shadow_parameters.x<=0.5 || index>=0x0fffffffu || !RC_ReceiverSoftEligible(light)) return;
    float score=dot(unshadowed,vec3(.2126,.7152,.0722));
    if(isnan(score) || isinf(score) || score<=0.0) return;
    if(score>rcShadowBest) {
        rcShadowSecond=rcShadowBest; rcShadowBest=score; rcShadowSource=index+1u;
        rcShadowCenter=any(greaterThan(hardRGB,vec3(0)))?8u:0u;
        rcShadowHidden=hidden; rcShadowThrough=rcShadowLast;
    } else rcShadowSecond=max(rcShadowSecond,score);
}
/* Original selection: evaluates the light only once it is eligible. */
void RC_ReceiverShadowSelectHidden(uint index,RCLight light,vec3 position,vec3 normal,vec3 hardRGB,bool hidden)
{
    if(rcLighting.shadow_parameters.x<=0.5 || index>=0x0fffffffu || !RC_ReceiverSoftEligible(light)) return;
    vec3 direction; float distance;
    vec3 unshadowed=RC_EvaluateUnshadowedLight(light,position,normal,direction,distance);
    float score=dot(unshadowed,vec3(.2126,.7152,.0722));
    if(isnan(score) || isinf(score) || score<=0.0) return;
    if(score>rcShadowBest) {
        rcShadowSecond=rcShadowBest; rcShadowBest=score; rcShadowSource=index+1u;
        rcShadowCenter=any(greaterThan(hardRGB,vec3(0)))?8u:0u;
        rcShadowHidden=hidden; rcShadowThrough=rcShadowLast;
    } else rcShadowSecond=max(rcShadowSecond,score);
}
void RC_ReceiverShadowSelect(uint index,RCLight light,vec3 position,vec3 normal,vec3 hardRGB)
{
    RC_ReceiverShadowSelectHidden(index,light,position,normal,hardRGB,false);
}
/* The light grid proved the selected light's centre and outer rays blocked,
 * so RC_ReceiverSoftResult would return the hard result unchanged. */
bool RC_ReceiverShadowHidden() { return rcShadowSource!=0u && rcShadowHidden; }
uint RC_ReceiverShadowMetadata() { return (rcShadowSource<<4u)|rcShadowCenter; }
vec3 RC_ReceiverShadowThrough() { return rcShadowThrough; }
float RC_ReceiverShadowDominance()
{
    return rcShadowSource==0u?0.0:smoothstep(0.0,.25,(rcShadowBest-rcShadowSecond)/max(rcShadowBest,1e-20));
}
#endif
