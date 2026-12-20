#pragma once
#include <DirectXMath.h>
#include <cmath>
#include <cstdint>
#include <vector>

struct ScreenPoint { float x,y,z,rhw; };
struct Viewport { float x,y,width,height; };

inline bool BuildReferenceMask(std::uint32_t count,const std::uint16_t* indices,
    std::uint32_t indexCount,std::vector<std::uint8_t>& used,std::uint32_t& first) {
    if(!count || count>65536 || (!indices && indexCount) || (indices && !indexCount) || indexCount>3000000)
        return false;
    try { used.assign(count,indices?0:1); } catch(...) { return false; }
    first=indices?indices[0]:0;
    if(indices) for(std::uint32_t i=0;i<indexCount;i++) {
        if(indices[i]>=count) return false;
        used[indices[i]]=1;
    }
    return true;
}

inline bool ScreenToWorld(const ScreenPoint& p,const Viewport& viewport,
    DirectX::FXMMATRIX inverseViewProjection,DirectX::XMFLOAT3& result) {
    using namespace DirectX;
    if(!std::isfinite(p.x)||!std::isfinite(p.y)||!std::isfinite(p.z)||
       !std::isfinite(p.rhw)||p.rhw<=0 || viewport.width<=0 || viewport.height<=0)
        return false;
    XMVECTOR clip=XMVectorSet(2*(p.x-viewport.x)/viewport.width-1,
        1-2*(p.y-viewport.y)/viewport.height,p.z,1);
    XMVECTOR world=XMVector4Transform(clip,inverseViewProjection);
    float w=XMVectorGetW(world);
    if(!std::isfinite(w)||std::abs(w)<1e-12f) return false;
    XMStoreFloat3(&result,XMVectorScale(world,1/w));
    return std::isfinite(result.x)&&std::isfinite(result.y)&&std::isfinite(result.z);
}
