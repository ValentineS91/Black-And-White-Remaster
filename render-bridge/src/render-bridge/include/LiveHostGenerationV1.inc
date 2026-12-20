// Included in the retained LiveHost anonymous namespace after MainAdapter.
bool RefreshGenerationLand(bool record) noexcept {
    bool changed=false;
    if(!LandActivation.read(&ReadMetadata,ActiveLand,changed)) {
        if(record && GenerationLandKey) Event("\"event\":\"land1-native-inputs-revoked\",\"block\":36");
        GenerationJoin.revoke(); QueuedProof.clear(); GenerationLandKey=0; ActiveLand.landKey=0;
        return false;
    }
    if(changed) {
        GenerationJoin.revoke(); QueuedProof.clear();
        if(record) Event("\"event\":\"land1-native-inputs-verified\",\"block\":36,\"generated_surface_pixels_read\":false");
    }
    GenerationLandKey=ActiveLand.landKey;
    return true;
}
std::uint32_t CaptureGenerationProducer(void*, const EntryView& entry) noexcept {
    CompletedRecipeTicket = 0;
    if(entry.blockIndex!=generation_v1::Block36) return 0;
    LockedPage page;
    ProducerIdentity identity;
    std::uintptr_t texture=0;
    Surface* surface=nullptr;
    if(Ready && GetCurrentThreadId()==EntryThread &&
        MainAdapter.FindLockedPage(entry.data,entry.pitchPixels,page) &&
        Identity(entry.blockIndex,identity,&texture))
        surface=Find(reinterpret_cast<IDirectDrawSurface7*>(page.token.surface7));
    Mutex guard(StateLock);
    if(!surface || !Ready || !GenerationQuery || !surface->trusted || !surface->locked ||
        surface->lockThread!=GetCurrentThreadId() || !Same(Token(*surface),page.token)) {
        GenerationJoin.cancelPending();
        return 0;
    }
    if(!RefreshGenerationLand(true)) return 0;
    return generation_v1::captureBeforeProducer(GenerationJoin,entry,identity,texture,page,
        GenerationLandKey,&ReadMetadata);
}

void FinishGenerationProducer(void*,std::uint32_t ticket,bool completed) noexcept {
    if(completed) {
        CompletedRecipeTicket=ticket;
    } else {
        Mutex guard(StateLock);
        GenerationJoin.cancel(ticket);
    }
}

// Native SetTexture still runs exactly once. Refuse use during another stage
// zero call and refuse a bind query overtaken by any newer stage zero call.
class GenerationStageZeroCall {
    bool active_=false, returned_=false;
    std::uint64_t stamp_=0;
public:
    void Begin(DWORD stage) noexcept {
        if(stage) return;
        Mutex guard(StateLock);
        ++GenerationStageZeroCalls;
        active_=true;
        if(NextGenerationBindStamp) {
            stamp_=NextGenerationBindStamp++;
            LastGenerationBindStamp=stamp_;
        } else {
            GenerationJoin.revoke();
        }
    }
    void Returned() noexcept { returned_=true; }
    bool LatestLocked() const noexcept {
        return stamp_ && stamp_==LastGenerationBindStamp && GenerationStageZeroCalls==1;
    }
    ~GenerationStageZeroCall() noexcept {
        if(!active_) return;
        FpGuard fp; ErrorGuard errors;
        Mutex guard(StateLock);
        if(!returned_) GenerationJoin.setTexture(0,S_OK,{},0);
        --GenerationStageZeroCalls;
    }
};

bool CurrentGenerationUploadLocked(IDirect3DDevice7* device,Surface* surface,
                                   PlainToken token,std::uint64_t generation) noexcept {
    return Ready && DeviceState.trusted && device==DeviceState.receiver && surface &&
        surface->trusted && generation && surface->block==generation_v1::Block36 &&
        surface->uploaded==generation && Same(token,Token(*surface)) && CurrentIdentity(*surface);
}

void ObserveGenerationStageZero(IDirect3DDevice7* device,IDirectDrawSurface7* receiver,
                                Surface* surface,PlainToken token,std::uint64_t generation,
                                HRESULT result,const GenerationStageZeroCall& call) noexcept {
    GenerationBackendQuery query=nullptr;
    {
        Mutex guard(StateLock);
        GenerationJoin.setTexture(0,result,{},0);
        if(GetCurrentThreadId()==EntryThread && call.LatestLocked() &&
            CurrentGenerationUploadLocked(device,surface,token,generation))
            query=GenerationQuery;
    }
    if(!query) return;

    IDirect3DTexture9* backend=nullptr;
    const HRESULT verified=query(device,receiver,&backend);
    if(verified==S_OK && backend) {
        Mutex guard(StateLock);
        if(query==GenerationQuery && call.LatestLocked() &&
            CurrentGenerationUploadLocked(device,surface,token,generation)) {
            GenerationJoin.setTexture(0,result,
                {reinterpret_cast<std::uintptr_t>(device),Token(*surface),
                 reinterpret_cast<std::uintptr_t>(backend),surface->blockAddress,surface->texture},
                generation);
        }
    }
    if(backend) reinterpret_cast<IUnknown*>(backend)->Release();
}

bool CurrentGenerationProofLocked(IDirect3DDevice7* device,Surface* surface,IDirect3DTexture9* backend,
                                   std::uintptr_t canonicalBlock,generation_v1::CurrentStageZeroProof& proof) noexcept {
    if(!surface || !backend || !GenerationQuery || !GenerationLandKey || GenerationStageZeroCalls ||
        GetCurrentThreadId()!=EntryThread || surface->blockAddress!=canonicalBlock ||
        !CurrentGenerationUploadLocked(device,surface,Plain(Token(*surface)),surface->uploaded))
        return false;
    proof={{reinterpret_cast<std::uintptr_t>(device),Token(*surface),
            reinterpret_cast<std::uintptr_t>(backend),canonicalBlock,surface->texture},
           surface->uploaded,true,true,true,true};
    return true;
}
