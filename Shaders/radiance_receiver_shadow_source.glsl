#ifndef RC_RECEIVER_SHADOW_SOURCE_GLSL
#define RC_RECEIVER_SHADOW_SOURCE_GLSL
/* How large a light is as a source of shadows: a radius in world units for a
 * point or spot light, the tangent of its angular radius for the sun. A map
 * may give a light its own in area_axis.w, above zero, or none at all, below
 * zero; a light with neither has the renderer's setting. Emissive
 * rectangles have their own extent and are not asked. */
float RC_ReceiverSourceSize(RCLight light)
{
    bool sun=light.metadata.x==RC_LIGHT_DIRECTIONAL;
    float own=light.area_axis.w;
    float size=own>0.0?own:own<0.0?0.0:sun?rcLighting.shadow_parameters.z:rcLighting.shadow_parameters.y;
    return sun?tan(size):size;
}
/* Query-free eligibility. Fractional quality>=1 emissive visibility cannot
 * be encoded in one centre bit and already has its existing four-ray path. */
bool RC_ReceiverSoftEligible(RCLight light)
{
    if(light.color_intensity.w<=0.0 || RC_IsLocalMinLight(light)) return false;
    if(light.metadata.x==RC_LIGHT_DIRECTIONAL || light.metadata.x==RC_LIGHT_POINT || light.metadata.x==RC_LIGHT_SPOT)
        return RC_ReceiverSourceSize(light)>0.0;
    if(light.metadata.x!=RC_LIGHT_EMISSIVE || rcLighting.bounce_parameters.y<0.5) return false;
    vec3 axis,tangent,bitangent;
    return RC_EmissiveBasis(light,axis,tangent,bitangent);
}
void RC_ReceiverShadowBasis(vec3 direction,out vec3 tangent,out vec3 bitangent)
{
    vec3 axis=abs(direction.z)<.999?vec3(0,0,1):vec3(0,1,0);
    tangent=normalize(cross(axis,direction)); bitangent=cross(direction,tangent);
}
#endif
