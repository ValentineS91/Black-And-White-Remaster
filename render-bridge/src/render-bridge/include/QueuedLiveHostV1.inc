// Included in LiveHost after MainAdapter and RefreshGenerationLand.
constexpr std::uintptr_t QueueLockReturn=0x8711AA, QueueUnlockReturn=0x871DE2;

bool CurrentQueuedJob(Surface* surface,JobView& view,std::uintptr_t& texture,
                      std::uint64_t& stepScope) noexcept {
    void* job=nullptr; DWORD callback=0;
    return Ready && surface->queuedJob && GetCurrentThreadId()==EntryThread &&
        MainAdapter.CurrentJob(job,stepScope) && reinterpret_cast<std::uintptr_t>(job)==surface->queuedJob &&
        ReadNativeJob(job,view,&texture,&callback) && callback==surface->queuedCallback &&
        view.staging==surface->receiver &&
        view.producer.blockIndex==generation_v1::Block36;
}

void ObserveQueuedLock(Surface* surface,const void* caller,const DDSURFACEDESC2* desc,HRESULT result) noexcept {
    if(!surface->queuedJob || reinterpret_cast<std::uintptr_t>(caller)!=QueueLockReturn) return;
    JobView view={}; std::uintptr_t texture=0; std::uint64_t stepScope=0;
    LockedPage page={};
    // 0x871D70 writes job+0x1c only after the native Lock returns. Validate
    // this lock's pitch from the actual descriptor and compare job pitch at Unlock.
    const bool current=result==S_OK && desc && desc->lPitch>0 && !(desc->lPitch&1) &&
        CurrentQueuedJob(surface,view,texture,stepScope) &&
        MainAdapter.FindLockedPage(desc->lpSurface,desc->lPitch/2,page);
    Mutex guard(StateLock);
    generation_v1::CornerSnapshot corners={};
    if(!current || !Ready || !GenerationQuery || !surface->trusted || !surface->locked ||
        surface->lockThread!=EntryThread || !Same(Token(*surface),page.token) ||
        !generation_v1::detail::exact256Lock(page,desc->lpSurface,desc->lPitch/2) ||
        !generation_v1::detail::readScalarCorners(&ReadMetadata,view.producer,corners) ||
        !RefreshGenerationLand(false)) {
        QueuedProof.invalidate(reinterpret_cast<std::uintptr_t>(surface->receiver));
        return;
    }
    QueuedProof.beginLock({surface->queuedJob,view.producer.nativeBlock,texture,page.token,
        stepScope,GenerationLandKey,view.step,desc->lPitch/2},corners);
}

std::uint64_t PrepareQueuedUnlock(Surface* surface,RECT* rect,const void* caller) noexcept {
    if(!surface->queuedJob) return 0;
    JobView view={}; std::uintptr_t texture=0; std::uint64_t stepScope=0;
    const bool current=!rect && reinterpret_cast<std::uintptr_t>(caller)==QueueUnlockReturn &&
        CurrentQueuedJob(surface,view,texture,stepScope);
    Mutex guard(StateLock);
    generation_v1::CornerSnapshot corners={};
    if(!current || !Ready || !surface->trusted || !surface->locked || surface->lockThread!=EntryThread ||
        !generation_v1::detail::readScalarCorners(&ReadMetadata,view.producer,corners)) {
        QueuedProof.invalidate(reinterpret_cast<std::uintptr_t>(surface->receiver));
        return 0;
    }
    return QueuedProof.prepareUnlock({surface->queuedJob,view.producer.nativeBlock,texture,
        Token(*surface),stepScope,GenerationLandKey,view.step,view.pitchPixels},corners)?stepScope:0;
}

void FinishQueuedUnlock(std::uint64_t stepScope,HRESULT result) noexcept {
    if(!stepScope) return;
    Mutex guard(StateLock);
    QueuedProof.finishUnlock(stepScope,result);
}
