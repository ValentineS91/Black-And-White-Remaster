// Diagnostic provenance only; no rendering predicate or native patch.
namespace native_landscape_trace_v1 {
static bool bodyValid=false;
static const char* bodyReason="not_configured";
static constexpr char dispatcherBodyDigest[] = "a539211f520e4385fa4eed938ef0c0ca298ca826dd4ed200bc9522f003914e57";
static __declspec(noinline) bool SafeRead(void* output,const void* input,size_t bytes) {
    if(!output || !input || !bytes || reinterpret_cast<uintptr_t>(input)>UINTPTR_MAX-bytes)return false;
    return bw_safe_read::Copy(output,input,bytes,_ReturnAddress());
}
static void Configure(bool enabled,uintptr_t imageBase) {
    if(!enabled)return;
    ShadowOwnerGuard guard;
    bodyValid=false;bodyReason="image_base_not_00400000";
    if(imageBase!=0x00400000)return;
    unsigned char bytes[271]={};
    bodyReason="dispatcher_body_unreadable";
    if(!SafeRead(bytes,reinterpret_cast<const void*>(0x0082f810),sizeof(bytes)))return;
    bodyReason="dispatcher_body_mismatch";
    if(!bw_signature::Matches(bytes,sizeof(bytes),dispatcherBodyDigest))return;
    bodyValid=true;bodyReason="exact_loaded_body";
}
struct EntryScope;
static thread_local const EntryScope* currentEntry=nullptr;
struct EntryScope {
    IDirect3DDevice7* device;
    void* caller;
    const void* returnSlot;
    void* expectedEntry;
    const EntryScope* previous;
    bool pushed;
    EntryScope(bool enabled,IDirect3DDevice7* d,void* c,const void* slot,void* entry):pushed(false) {
        if(!enabled)return;
        ShadowOwnerGuard guard;
        device=d;caller=c;returnSlot=slot;expectedEntry=entry;
        previous=currentEntry;currentEntry=this;pushed=true;
    }
    ~EntryScope() {
        if(!pushed)return;
        // Preserve output state from the original draw, independently of input.
        ShadowOwnerGuard guard;currentEntry=previous;
    }
};
struct Parent {
    bool valid=false,stackRead=false;
    DWORD address=0;
    unsigned landscapeSubmission=0;
    const char* reason="no_ingress_anchor";
};
static unsigned Submission(DWORD address) {
    switch(address){case 0x00875574:return 1;case 0x00875627:return 2;
        case 0x00875810:return 3;case 0x00875b9d:return 4;default:return 0;}
}
static Parent ReadParent(const void* slot) {
    Parent p;p.reason="return_slot_invalid";
    const uintptr_t anchor=reinterpret_cast<uintptr_t>(slot);
    if(!anchor || anchor>UINTPTR_MAX-0x30-sizeof(DWORD))return p;
    p.reason="return_slot_unaligned";
    if(anchor&3)return p;
    const NT_TIB* tib=reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    const uintptr_t limit=reinterpret_cast<uintptr_t>(tib->StackLimit);
    const uintptr_t base=reinterpret_cast<uintptr_t>(tib->StackBase);
    p.reason="return_slot_outside_current_stack";
    if(anchor<limit || anchor+0x30+sizeof(DWORD)>base)return p;
    p.stackRead=true;p.reason="parent_slot_unreadable";
    if(!SafeRead(&p.address,reinterpret_cast<const void*>(anchor+0x30),sizeof(DWORD)))return p;
    p.valid=true;p.landscapeSubmission=Submission(p.address);
    p.reason=p.landscapeSubmission?"known_landscape_submission":"other_parent";
    return p;
}
static Parent Observe(IDirect3DDevice7* device,void* caller) {
    ShadowOwnerGuard guard;Parent p;
    const EntryScope* e=currentEntry;
    if(!e)return p;
    p.reason="ingress_device_or_caller_mismatch";
    if(e->device!=device || e->caller!=caller)return p;
    p.reason="immediate_caller_not_0082f919";
    if(caller!=reinterpret_cast<void*>(0x0082f919))return p;
    if(!bodyValid){p.reason=bodyReason;return p;}
    p.reason="direct_vtable_unreadable";
    void** actualTable=nullptr;
    if(!SafeRead(&actualTable,device,sizeof(actualTable)))return p;
    p.reason="direct_vtable_not_owned";
    if(actualTable!=TraceTable || !e->expectedEntry || TraceTable[26]!=e->expectedEntry)return p;
    return ReadParent(e->returnSlot);
}
static void WriteParent(IDirect3DDevice7* device,void* caller) {
    const Parent p=Observe(device,caller);
    fprintf(LogFile,",\"native_parent\":{\"address\":");
    if(p.valid)fprintf(LogFile,"%lu",p.address);else fprintf(LogFile,"null");
    fprintf(LogFile,",\"valid\":%s,\"reason\":\"%s\",\"stack_read\":%s,\"landscape_submission\":%u,\"dispatcher_body_verified\":%s}",
        p.valid?"true":"false",p.reason,p.stackRead?"true":"false",p.landscapeSubmission,bodyValid?"true":"false");
}
} // namespace native_landscape_trace_v1
