#include "renderer/beam_renderer.hpp"
#include "renderer/draw_counter.hpp"
#include "renderer/effect_visibility.hpp"
#include "renderer/growing_buffer.hpp"
#include "renderer/presentation_switches.hpp"
#include "renderer/render_transform.hpp"
#include "renderer/shader_utils.hpp"
#include "renderer/texture_cache.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace osc::renderer {
std::array<BeamVertex, 6> beam_vertices(Vector3 a, Vector3 b,
                                      const EmitterBlueprintData& bp, f32 width) {
    Vector3 d{a.x-b.x, a.y-b.y, a.z-b.z};
    const f32 length=std::sqrt(d.x*d.x+d.y*d.y+d.z*d.z);
    if (length>0) { d.x/=length; d.y/=length; d.z/=length; }
    const f32 v=bp.beam_repeat_rate!=0 ? length*bp.beam_repeat_rate : 1.0f;
    const Vector3 opposite{-d.x,-d.y,-d.z};
    BeamVertex q[4] = {
        {a,d,width,bp.beam_start_color,{1,0,bp.beam_u_shift,bp.beam_v_shift}},
        {b,d,width,bp.beam_end_color,{1,v,bp.beam_u_shift,bp.beam_v_shift}},
        {a,opposite,width,bp.beam_start_color,{0,0,bp.beam_u_shift,bp.beam_v_shift}},
        {b,opposite,width,bp.beam_end_color,{0,v,bp.beam_u_shift,bp.beam_v_shift}},
    };
    return {q[0],q[1],q[2],q[2],q[1],q[3]};
}

PipelineBuilder beam_pipeline(u32 mode) {
    // How a beam is blended goes by the same numbers as with the other effects (Moho
    // 0x1008b757).
    return particle_fx_pipeline(ParticleFx::Beam, mode);
}

std::vector<BeamDraw> collect_beams(const picture::Picture& picture,
    EmitterBlueprintCache& cache, lua_State* L,
    const RenderTransformInterpolator& transforms,
    const picture::Sight* sight, BeamStats& stats,
    const EmitterView* view) {
    using What=picture::Effect::What;
    stats={};
    std::vector<BeamDraw> out;
    const u32 fidelity=graphics_fidelity();
    for (const auto& piece:picture.effects->pieces) for (const auto& shared:piece->beams) {
        const auto& fx=*shared;
        ++stats.matched;
        // CreateBeamEmitter alone puts it nowhere, AttachBeamToEntity does. One that is still
        // free is counted and not drawn.
        if (fx.what==What::LooseBeam && fx.on==0) {
            ++stats.unimplemented; continue;
        }
        const auto* owner=picture.find(fx.on);
        const auto* target=picture.find(fx.to);
        if (!owner || owner->destroyed ||
            (fx.what==What::BeamBetween && (!target || target->destroyed))) {
            ++stats.orphaned; continue;
        }
        Vector3 start,end;
        const bool weapon=owner->kind==picture::Kind::Beam;
        if (weapon) {
            // The beam of a weapon goes from the muzzle to what it has hit. The engine writes
            // its length with every shot (Moho 0x102588eb).
            const auto* beam=picture.find_beam(owner->id);
            if (!beam) {
                ++stats.invalid; continue;
            }
            start=beam->from; end=beam->to;
            // One end in sight is enough (Moho 0x1023b93e): a laser out of the fog is seen by
            // whom it hits.
            if (!effect_position_visible(picture,sight,start.x,start.z,beam->side) &&
                !effect_position_visible(picture,sight,end.x,end.z,beam->side)) {
                ++stats.hidden; continue;
            }
        } else {
            start=transforms.bone_position(*owner,fx.bone);
            start.x+=fx.offset.x; start.y+=fx.offset.y; start.z+=fx.offset.z;
            if (!effect_visible(picture,sight,fx,start.x,start.z)) {
                ++stats.hidden; continue;
            }
        }
        const auto* bp=L ? cache.get(fx.blueprint,L) : nullptr;
        if (!bp || bp->bp_class!=EmitterClass::Beam || bp->beam_blend>=5) {
            ++stats.unimplemented; continue;
        }
        if (!bp->at_fidelity[fidelity]) continue;
        if (weapon) {
            ++stats.weapon;
        } else if (target) {
            end=transforms.bone_position(*target,fx.to_bone);
        } else {
            // Along the bone, not along the unit.
            const auto direction=transforms.bone_frame(*owner,fx.bone).axes[2];
            const f32 length=fx.length.value_or(bp->beam_length);
            end={start.x+direction.x*length,start.y+direction.y*length,
                 start.z+direction.z*length};
        }
        const f32 width=fx.thickness.value_or(bp->beam_thickness);
        const f32 dx=end.x-start.x,dy=end.y-start.y,dz=end.z-start.z;
        if (!(width>0) || !std::isfinite(width) ||
            !std::isfinite(dx*dx+dy*dy+dz*dz) || dx*dx+dy*dy+dz*dz==0) {
            ++stats.invalid; continue;
        }
        // The nearer end against LODCutoff, either end within 15 ogrids of the screen (Moho
        // 0x1023b600).
        if (view) {
            const auto width_at=[&](const Vector3& p) {
                const auto& m=view->lod_plane;
                return p.x*m[0]+p.y*m[1]+p.z*m[2]+m[3];
            };
            const auto on_screen=[&](const Vector3& p) {
                return view->frustum.is_sphere_visible(p.x,p.y,p.z,15.0f);
            };
            if ((bp->lod_cutoff>0 &&
                 std::min(width_at(start),width_at(end))>bp->lod_cutoff) ||
                (!on_screen(start) && !on_screen(end))) {
                ++stats.culled; continue;
            }
        }
        out.push_back({beam_vertices(start,end,*bp,width),bp->texture_path,bp->beam_blend});
    }
    return out;
}

void BeamRenderer::init(VkDevice device,VmaAllocator allocator,VkRenderPass pass,
                       VkDescriptorSetLayout texture,VkDescriptorSetLayout scene) {
    auto vert=compile_glsl(device,shaders::beam_vert,"beam_vert",true);
    auto frag=compile_glsl(device,shaders::beam_frag,"beam_frag",false);
    if (!vert || !frag) throw std::runtime_error("TBeam shader compilation failed");
    const VkVertexInputBindingDescription binding{0,sizeof(BeamVertex),VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription attrs[] = {
        {0,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(BeamVertex,position)},
        {1,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(BeamVertex,direction)},
        {2,0,VK_FORMAT_R32_SFLOAT,offsetof(BeamVertex,half_width)},
        {3,0,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(BeamVertex,color)},
        {4,0,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(BeamVertex,uv_scroll)}};
    for (u32 mode=0;mode<5;++mode) {
        auto builder=beam_pipeline(mode);
        builder.set_shaders(vert,frag).set_vertex_input(&binding,1,attrs,5)
            .set_descriptor_set_layout(texture).add_descriptor_set_layout(scene);
        pipelines_[mode]=mode==0 ? builder.build(device,pass,&layout_)
                                : builder.build_variant(device,pass,layout_);
        if (!pipelines_[mode]) throw std::runtime_error("TBeam pipeline creation failed");
    }
    vkDestroyShaderModule(device,vert,nullptr);
    vkDestroyShaderModule(device,frag,nullptr);
    for (u32 i=0;i<FRAMES;++i) {
        VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        buffer.size=MAX_BEAMS*6*sizeof(BeamVertex);
        buffer.usage=VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        VmaAllocationCreateInfo allocation{};
        allocation.usage=VMA_MEMORY_USAGE_CPU_TO_GPU;
        allocation.flags=VMA_ALLOCATION_CREATE_MAPPED_BIT;
        allocation.requiredFlags=VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        VmaAllocationInfo info{};
        if (vmaCreateBuffer(allocator,&buffer,&allocation,&buffers_[i].buffer,
                            &buffers_[i].allocation,&info)!=VK_SUCCESS)
            throw std::runtime_error("TBeam buffer allocation failed");
        mapped_[i]=info.pMappedData;
    }
}

void BeamRenderer::update(const picture::Picture& picture,EmitterBlueprintCache& cache,
    lua_State* L,TextureCache& textures,u32 fi,
    const RenderTransformInterpolator& transforms,
    const picture::Sight* sight,const EmitterView* view) {
    const auto beams=collect_beams(picture,cache,L,transforms,sight,stats_,view);
    draws_.clear();
    for (const auto& beam:beams) {
        const auto* texture=beam.texture.empty() ? nullptr : textures.get(beam.texture);
        if (!texture) { ++stats_.waiting; continue; }
        if (draws_.size()>=MAX_BEAMS) {
            static bool said=false;
            say_limit_once(said,"Beams",MAX_BEAMS);
            ++stats_.overflow; continue;
        }
        const u32 first=static_cast<u32>(draws_.size())*6;
        std::memcpy(static_cast<BeamVertex*>(mapped_[fi])+first,
                    beam.vertices.data(),sizeof(BeamVertex)*6);
        draws_.push_back({texture->descriptor_set,beam.mode,first});
        ++stats_.submitted;
    }
}
void BeamRenderer::render(VkCommandBuffer cmd,VkDescriptorSet scene,u32 fi) {
    if (draws_.empty()) return;
    const VkDeviceSize offset=0;
    vkCmdBindVertexBuffers(cmd,0,1,&buffers_[fi].buffer,&offset);
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout_,1,1,&scene,0,nullptr);
    for (const auto& draw:draws_) {
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipelines_[draw.mode]);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout_,0,1,&draw.texture,0,nullptr);
        cmd_draw(cmd,6,1,draw.first,0);
    }
}
void BeamRenderer::destroy(VkDevice device,VmaAllocator allocator) {
    for (auto& pipeline:pipelines_) {
        if (pipeline) vkDestroyPipeline(device,pipeline,nullptr);
        pipeline=VK_NULL_HANDLE;
    }
    if (layout_) vkDestroyPipelineLayout(device,layout_,nullptr);
    layout_=VK_NULL_HANDLE;
    for (auto& buffer:buffers_) {
        if (buffer.buffer) vmaDestroyBuffer(allocator,buffer.buffer,buffer.allocation);
        buffer={};
    }
    draws_.clear();
}
} // namespace osc::renderer
