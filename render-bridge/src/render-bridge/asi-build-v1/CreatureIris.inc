// Shared table with tools/buildings/creature_iris.py. Zero keeps the installed eye.
struct IrisStyle { const char* model; const char* name; const char* rgb; float x, y; };
static constexpr IrisStyle irisStyles[] = {
    {"CreatureMesh/C_leopard_base.l3d", "leopard", "DDA63F", 0.25f, 1.00f},
    {"CreatureMesh/C_Lion_base.l3d", "lion", "CC8236", 0.73f, 1.00f},
    {"CreatureMesh/A_Tiger2_Base.l3d", "tiger", "DDA44A", 0.66f, 1.00f},
    {"CreatureMesh/C_wolf_base.l3d", "wolf", "E39834", 0.91f, 1.00f},
    {"CreatureMesh/A_Bear_Boned_base.l3d", "bear", "99572F", 1.00f, 1.00f},
    {"CreatureMesh/C_Polar_Bear_Base.l3d", "polar", "81A2AE", 1.00f, 1.00f},
    {"CreatureMesh/C_Ape_Boned_Base.l3d", "ape", "AD683A", 1.00f, 1.00f},
    {"CreatureMesh/C_CHIMP_base.l3d", "chimp", "AD7038", 1.00f, 1.00f},
    {"CreatureMesh/C_gorilla_boned_base.l3d", "gorilla", "915332", 1.00f, 1.00f},
    {"CreatureMesh/C_mandrill_boned_base.l3d", "mandrill", "D48D44", 1.00f, 1.00f},
    {"CreatureMesh/C_Cow_Boned.l3d", "cow", "A96137", 1.00f, 0.69f},
    {"CreatureMesh/C_Sheep_Base.l3d", "sheep", "CFAC61", 1.00f, 0.36f},
    {"CreatureMesh/C_rhino_base.l3d", "rhino", "AF723E", 1.00f, 1.00f},
    {"CreatureMesh/A_horse_boned.l3d", "horse", "A95D34", 1.00f, 0.64f},
    {"CreatureMesh/C_zebra_base.l3d", "zebra", "A36B3C", 1.00f, 0.64f},
    {"CreatureMesh/A_Greek_Boned_base.l3d", "ogre", "A5AC50", 0.84f, 1.00f},
    {"CreatureMesh/C_Tortoise_Base.l3d", "tortoise", "91A450", 1.00f, 1.00f},
};
static bool creatureIris = false;
// Sample skin in world space so neighbouring bodies do not steal each other's eyes.
// Keep copies only. Instance buffers can be reused before the next eye submission.
struct IrisOwner {
    DWORD object;
    LONG frame;
    unsigned style, count;
    float eyeScale;
    float sample[512][3];
    DWORD coat[512];
};
static thread_local std::vector<IrisOwner> irisOwners;
// The game generally submits the body immediately before its two eyes.
// A culled body may submit eyes alone. Never reserve a third eye, a different
// scale, or a distant eye for the previous body. Owner storage is fixed after
// the first resize and a new body submission clears the pair.
struct IrisPair {
    const IrisOwner* skin;
    unsigned count;
    float radius2;
    struct Eye { float x,y,z; const IrisOwner* owner; } eyes[2];
};
static thread_local IrisPair irisPair={};
static void NoteIrisOwner(const Replacement& rep, DWORD object, const float* root,
                          const unsigned char* verts, size_t count, std::uint32_t levels, float evil) {
    const auto& model=rep.original;
    if (!object || !count || model.compare(0,13,"CreatureMesh/")) return;
    for (unsigned i=0; i<sizeof(irisStyles)/sizeof(*irisStyles); ++i) {
        if (_stricmp(model.c_str(),irisStyles[i].model)) continue;
        if (irisOwners.empty()) {
            try { irisOwners.resize(32); } catch (...) { return; }
        }
        IrisOwner* slot = nullptr;
        for (auto& o: irisOwners) {
            if (o.object == object && o.frame == Frames) { slot=&o; break; }
            if (!o.object || o.frame < Frames-1) slot=&o;
        }
        if (!slot) return;
        if (slot->frame != Frames || slot->object != object) {
            slot->count=0;
            slot->eyeScale=1.f;
            slot->style=i+1;
            slot->frame=Frames;
            slot->object=object;
        }
        irisPair={slot};
        // Recess the moving eye behind the brow as the red cap appears.
        // Restore its exact authored transform at full evil.
        if (rep.leopardEvil>=0 && evil>.75f && evil<1.f) {
            const float t=(std::min)(1.f,16.f*(std::min)(evil-.75f,1.f-evil));
            slot->eyeScale=1.f-.85f*t*t*(3.f-2.f*t);
        }
        const size_t step=(count+255)/256;
        for (size_t j=0; j<count && slot->count<512; j+=step) {
            const unsigned at=slot->count++;
            auto q=slot->sample[at];
            memcpy(q,verts+40*j,12);
            for (int k=0;k<3;++k) q[k]+=root[k];
            // Use the skin, excluding accessory meshes such as teeth and horns.
            slot->coat[at]=0;
            if (rep.primitive || rep.sharedAlbedo<0 || size_t(rep.sharedAlbedo)>=sharedAlbedos.size()) continue;
            const auto& tex=sharedAlbedos[rep.sharedAlbedo];
            if (tex.texW<=0 || tex.texH<=0 || tex.texels.empty()) continue;
            const float u=rep.uv[2*j],v=rep.uv[2*j+1];
            if (!std::isfinite(u) || !std::isfinite(v)) continue;
            const int col=(std::min)(tex.texW-1,int((u-std::floor(u))*tex.texW));
            const int row=(std::min)(tex.texH-1,int((v-std::floor(v))*tex.texH));
            const size_t pixel=(size_t(row)*tex.texW+col)*4;
            if (pixel+3>=tex.texels.size()) continue;
            DWORD c=0xff000000u;
            for (int ch=0;ch<3;++ch) {
                int b=tex.texels[pixel+ch];
                for (size_t m=0;m<rep.morphs.size() && m<8;++m) {
                    int w=int((levels>>(4*m))&15u);
                    const auto& a=rep.morphs[m].texels;
                    if (w && a.size()==tex.texels.size())
                        b=(b*(morphSteps-w)+a[pixel+ch]*w+morphSteps/2)/morphSteps;
                }
                c |= DWORD(b)<<(ch*8);
            }
            slot->coat[at]=c;
        }
        return;
    }
}
// Only use a default when the face is culled but the lid still draws. Never
// transfer a previous colour to another creature, even one of the same species.
static DWORD FallbackLid(DWORD object, unsigned style, DWORD fresh) {
    struct Last { DWORD object, colour; unsigned style; LONG frame; };
    static thread_local Last history[32]={};
    auto& last=history[(object >> 4) & 31u];
    if (fresh) {
        last={object,fresh,style,Frames};
        return fresh;
    }
    if (last.object==object && last.style==style && last.frame<=Frames && last.frame>=Frames-6)
        return last.colour;
    static constexpr DWORD coat[]={
        0x996a36,0x78452b,0xad622b,0x665f54,0x5b3826,0xc8c2ab,
        0x915236,0x794528,0x433832,0x51423c,0x94634b,0x443933,
        0x78736c,0xc1b7a5,0x605f59,0x88594a,0x787034
    };
    static_assert(sizeof(coat)/sizeof(*coat)==sizeof(irisStyles)/sizeof(*irisStyles),"lid palette");
    return 0xff000000u | coat[style-1];
}
// The game can cull the body for several frames while still drawing both eyes.
// Track only centres and IDs, never a pointer into a recycled owner slot. A
// recovered draw cannot extend the four-frame lifetime of its source pose.
static unsigned CulledIris(const IrisOwner* owner, float x,float y,float z,
                           const D3DMATRIX& draw, DWORD* lid) {
    struct Track { DWORD object; unsigned style; LONG pose; float x,y,z,r2; };
    struct Batch { LONG frame; unsigned count; Track eyes[64]; };
    static thread_local Batch history[2]={};
    auto& now=history[Frames&1];
    const auto& prev=history[1-(Frames&1)];
    if (now.frame!=Frames) { now.frame=Frames; now.count=0; }
    for (unsigned i=0; i<now.count; ++i) {
        const auto& e=now.eyes[i];
        const float a=e.x-x,b=e.y-y,c=e.z-z;
        if (a*a+b*b+c*c<.000025f) {
            if (lid && !owner) *lid=FallbackLid(e.object,e.style,0);
            return e.style;
        }
    }
    if (lid || now.count==64) return 0;
    const float r2=draw._11*draw._11+draw._12*draw._12+draw._13*draw._13;
    if (!(r2>0.f)) return 0;
    if (owner) {
        now.eyes[now.count++]={owner->object,owner->style,owner->frame,x,y,z,r2};
        return owner->style;
    }
    if (prev.frame!=Frames-1) return 0;
    const Track* match=nullptr;
    for (unsigned i=0; i<prev.count; ++i) {
        const auto& e=prev.eyes[i];
        const float a=e.x-x,b=e.y-y,c=e.z-z;
        if (e.pose<Frames-4 || !(a*a+b*b+c*c<.09f && std::abs(e.r2-r2)<.02f*r2)) continue;
        if (match && (match->object!=e.object || match->style!=e.style)) return 0;
        match=&e;
    }
    if (!match) return 0;
    now.eyes[now.count++]={match->object,match->style,match->pose,x,y,z,r2};
    return match->style;
}
static unsigned IrisNear(float x,float y,float z,DWORD* lid=nullptr,D3DMATRIX* draw=nullptr) {
    const IrisOwner* owner=nullptr;
    unsigned style=0;
    float best=9.f, skinBest=9.f;
    auto& pair=irisPair;
    const auto* skin=pair.skin && pair.skin->frame==Frames ? pair.skin : nullptr;
    for (const auto& o: irisOwners) {
        if (!o.object || o.frame < Frames-1 || o.frame > Frames) continue;
        for (unsigned j=0;j<o.count;++j) {
            auto q=o.sample[j];
            float a=q[0]-x,b=q[1]-y,c=q[2]-z;
            float d=a*a+b*b+c*c;
            if (&o==skin && d<skinBest) skinBest=d;
            if (d<best) { style=o.style; best=d; owner=&o; }
        }
    }
    if (skin && draw) {
        // The CPU-projected iris and device lid translations differ slightly.
        // Carry the same owner through the glint and lid, never across frames.
        bool repeated=false;
        for (unsigned i=0; i<pair.count; ++i) {
            const auto& eye=pair.eyes[i];
            const float a=x-eye.x,b=y-eye.y,c=z-eye.z;
            if (a*a+b*b+c*c<.000025f) {
                owner=eye.owner;
                repeated=true;
                break;
            }
        }
        if (!lid && !repeated && pair.count<2) {
            const float r2=draw->_11*draw->_11+draw->_12*draw->_12+draw->_13*draw->_13;
            if (!pair.count) pair.radius2=r2;
            // Within 3% of the other eye radius and one local skin neighbourhood.
            if (r2>0.f && std::abs(r2-pair.radius2)<.06f*pair.radius2 && skinBest<1.4f)
                owner=skin;
            pair.eyes[pair.count++]={x,y,z,owner};
        }
        style=owner ? owner->style : 0;
    }
    if (draw && (!owner || (!lid && best<1.4f))) {
        const unsigned tracked=CulledIris(owner,x,y,z,*draw,lid);
        if (!owner) return tracked;
    }
    // The nearest sampled point can be from the prior pose. Use the current
    // transform of that same actor for both eyes, without changing colour selection.
    const IrisOwner* pose=owner;
    if (draw && leopardEyeTransition && owner && owner->frame!=Frames)
        for (const auto& o: irisOwners)
            if (o.object==owner->object && o.style==style && o.frame==Frames) { pose=&o; break; }
    if (draw && pose && pose->frame==Frames && pose->eyeScale<1.f) {
        const float s=pose->eyeScale;
        draw->_11*=s; draw->_12*=s; draw->_13*=s;
        draw->_21*=s; draw->_22*=s; draw->_23*=s;
        draw->_31*=s; draw->_32*=s; draw->_33*=s;
    }
    if (lid && owner) {
        float sum[3]={}, weight=0.f;
        for (unsigned j=0;j<owner->count;++j) {
            DWORD c=owner->coat[j];
            if (!c) continue;
            auto q=owner->sample[j];
            float a=q[0]-x,b=q[1]-y,d=q[2]-z;
            const float r2=a*a+b*b+d*d;
            if (r2>1.4f) continue;
            float w=1.f/(.08f+r2);
            weight+=w;
            for(int k=0;k<3;++k) sum[k]+=w*((c>>(8*k))&255u);
        }
        if (weight>0.f) {
            *lid=0xff000000u;
            for(int k=0;k<3;++k) *lid |= DWORD((std::max)(14.f,sum[k]/weight*.94f))<<(8*k);
        }
        *lid=FallbackLid(owner->object,owner->style,*lid);
    }
    return style;
}
