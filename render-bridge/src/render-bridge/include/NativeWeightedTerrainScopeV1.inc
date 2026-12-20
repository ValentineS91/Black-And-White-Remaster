// Included in the B237 primary-scope namespace, after Context and Record.
namespace weight_generation = bw_primary_generation_v1;
namespace weight_wire = bw_primary_terrain_weights_v1;

struct WeightRegistrationCache {
    IDirect3DDevice7* device;
    IDirect3DTexture9* texture;
    weight_generation::GenerationIdentity identity;
    std::uint32_t registration;
};

// These buffers are used only after the host establishes its owner thread.
// They hold no DirectDraw or D3D9 references after the call returns.
static WeightRegistrationCache weightCache = {};
static weight_generation::LandInputs weightLand = {};
static weight_generation::WeightPage weightPage = {};
static std::array<std::uint8_t, weight_generation::WeightImageBytes> weightPixels = {};

static bool TryBeginWeighted(Context& c, IDirect3DDevice7* device, const DrawContext& draw) {
    if (!registerWeights || !beginWeighted || draw.scratch || c.metadata.nativePageMode != 0 ||
        c.metadata.blockIndex != weight_generation::Block36) return false;
    weight_generation::Recipe recipe = {};
    if (!bw_live_metadata::readSynchronousGeneration(device, c.surface, c.texture, draw.canonicalBlock, recipe))
        return false;
    c.weightGeneration = recipe.identity.generation;
    c.weightRecipe = recipe.identity.recipeId;

    wire::Context unlinked = c.metadata;
    // Base0 uses the full stage-zero page. Stored atlas offsets are unused.
    unlinked.flags &= ~wire::AtlasContext;
    unlinked.atlasU = unlinked.atlasV = 0;
    wire::Context candidate = unlinked;
    candidate.flags |= wire::GenerationLinked;
    candidate.landKey = recipe.identity.landKey;
    candidate.generation = recipe.identity.generation;
    candidate.recipeId = recipe.identity.recipeId;
    if (!weight_wire::validContext(candidate)) return false;

    if (weightCache.device != device || weightCache.texture != c.texture ||
        !weight_generation::detail::sameGeneration(weightCache.identity, recipe.identity)) {
        // Only one synchronous upload attempt per held generation, even when
        // registration is refused or a subsequent renderer reset evicts it.
        weightCache = {device, c.texture, recipe.identity, 0};
        weight_generation::Recipe current = {};
        if (!bw_live_metadata::readSynchronousGeneration(device, c.surface, c.texture,
                draw.canonicalBlock, current, &weightLand) ||
            !weight_generation::detail::sameGeneration(recipe.identity, current.identity) ||
            !weight_generation::bakeWeightPage(current, weightLand, weightPage) ||
            !weight_generation::copyWeightTexture(weightPage, weightPixels.data(),
                weight_generation::WeightRowBytes, weightPixels.size())) return false;
        std::uint32_t ack = 0;
        const auto hr = registerWeights(c.texture, &candidate, weightPixels.data(),
            static_cast<std::uint32_t>(weightPixels.size()), &ack);
        if (hr != S_OK || !ack) { Record("weight-registration-refused", c, hr); return false; }
        weightCache.registration = ack;
        c.weightRegistration = ack;
        Record("weight-page-registered", c, hr);
    }
    if (!weightCache.registration) return false;
    c.weightRegistration = weightCache.registration;

    wire::Context linked = unlinked;
    if (!bw_live_metadata::linkSynchronousGeneration(device, c.surface, c.texture,
            draw.canonicalBlock, recipe.identity, linked) ||
        !weight_wire::sameGeneration(candidate, linked)) return false;
    std::uint64_t token = 0;
    const auto hr = beginWeighted(c.texture, &linked, weightCache.registration, &token);
    if (hr != S_OK || !token) {
        if (token) (void)end(token);
        weightCache.registration = 0;
        Record("weighted-begin-refused", c, hr);
        return false;
    }
    c.metadata = linked;
    c.token = token;
    c.admitted = true;
    Record("weighted-scope-begun", c, hr);
    return true;
}
