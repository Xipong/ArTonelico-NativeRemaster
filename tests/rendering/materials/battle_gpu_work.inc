// Test observation of renderer commands, not GPU instruction counters.
struct BattleGpuWork {
    std::uint64_t passes{}, rectangle_clears{}, submits{}, direct_draws{}, direct_vertices{};
    std::uint64_t indirect_calls{}, indirect_records{}, indirect_vertices{};
    std::uint64_t dispatches{}, workgroups{}, cull_workgroups{}, image_copies{}, copied_texels{};
    std::uint64_t attachment_copy_bytes{}, buffer_copy_bytes{};
    BattleGpuWork &operator+=(const BattleGpuWork &v) {
#define ADD(part) part += v.part
        ADD(passes); ADD(rectangle_clears); ADD(submits); ADD(direct_draws); ADD(direct_vertices);
        ADD(indirect_calls); ADD(indirect_records); ADD(indirect_vertices);
        ADD(dispatches); ADD(workgroups); ADD(cull_workgroups); ADD(image_copies); ADD(copied_texels);
        ADD(attachment_copy_bytes); ADD(buffer_copy_bytes);
#undef ADD
        return *this;
    }
};
static BattleGpuWork *battle_gpu_work{};
static void battle_direct_draw(At1VkRenderPass pass,unsigned vertices,unsigned instances) {
    if (!battle_gpu_work || !pass || !vertices || !instances) return;
    ++battle_gpu_work->direct_draws;
    battle_gpu_work->direct_vertices+=std::uint64_t(vertices)*instances;
}
static void battle_copy_image(const At1VkTexelCopyTextureInfo *b,const At1VkExtent3D *n) {
    if (!battle_gpu_work) return;
    const auto texels=std::uint64_t(n->width)*n->height*n->depthOrArrayLayers;
    ++battle_gpu_work->image_copies;
    battle_gpu_work->copied_texels+=texels;
    const auto format=at1VkTextureGetFormat(b->texture);
    if (format==At1VkTextureFormat_RGBA8Unorm || format==At1VkTextureFormat_R32Uint ||
        format==At1VkTextureFormat_Depth32Float)
        battle_gpu_work->attachment_copy_bytes+=texels*4;
}
extern "C" void __real_at1VkRenderPassDraw(At1VkRenderPass,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
extern "C" void __wrap_at1VkRenderPassDraw(At1VkRenderPass pass,std::uint32_t vertices,std::uint32_t instances,
        std::uint32_t first,std::uint32_t base) {
    battle_direct_draw(pass,vertices,instances);
    __real_at1VkRenderPassDraw(pass,vertices,instances,first,base);
}
extern "C" At1VkBool __real_at1VkEncoderClearRenderRectangles(
    At1VkEncoder,const At1VkRenderPassDescriptor *,std::size_t,const At1VkRect2D *);
extern "C" At1VkBool __wrap_at1VkEncoderClearRenderRectangles(
    At1VkEncoder enc,const At1VkRenderPassDescriptor *pass,std::size_t count,const At1VkRect2D *rects) {
    const auto ok=__real_at1VkEncoderClearRenderRectangles(enc,pass,count,rects);
    if (battle_gpu_work && ok) battle_gpu_work->rectangle_clears+=count;
    return ok;
}
extern "C" void __real_at1VkEncoderCopyBufferToBuffer(
    At1VkEncoder,At1VkBuffer,std::uint64_t,At1VkBuffer,std::uint64_t,std::uint64_t);
extern "C" void __wrap_at1VkEncoderCopyBufferToBuffer(At1VkEncoder enc,At1VkBuffer a,std::uint64_t offset,
        At1VkBuffer b,std::uint64_t dest_offset,std::uint64_t bytes) {
    if (battle_gpu_work) battle_gpu_work->buffer_copy_bytes+=bytes;
    __real_at1VkEncoderCopyBufferToBuffer(enc,a,offset,b,dest_offset,bytes);
}
