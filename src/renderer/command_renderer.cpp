#include "renderer/command_renderer.hpp"
#include "renderer/draw_counter.hpp"
#include "renderer/camera.hpp"
#include "renderer/pipeline_builder.hpp"
#include "renderer/shader_utils.hpp"
#include "renderer/texture_cache.hpp"
#include "renderer/render_transform.hpp"
#include "sim/command_names.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "ui/console_var.hpp"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>
#include <optional>
#include <utility>
extern "C" {
#include <lua.h>
}

namespace osc::renderer {
namespace {
using V=std::array<f32,3>;

/// The orders retail draws lines for, by unit; the rest of what a mark needs is asked of the
/// graph. Whose place the player does not know is left out.
struct OrderReader {
    const sim::SimState& sim;
    const RenderTransformInterpolator* transforms;
    const ShownOrders& shown;
    i32 army = shown.army;

    V position(const sim::Entity& e) const {
        const auto p=transforms ? transforms->position(e) : e.position(); return {p.x,p.y,p.z};
    }
    std::optional<V> place(const sim::UnitCommand& cmd) const {
        // It leads nowhere, or nobody may know where.
        if(cmd.blip_lost || cmd.out_of_view || cmd.type==sim::CommandType::AssistCommander) return {};
        const V ground{cmd.target_pos.x,cmd.target_pos.y,cmd.target_pos.z};
        if(!cmd.target_id) return ground;
        const auto* t=sim.entity_registry().find(cmd.target_id);
        if(const auto* record=sim.recon_presentation_for(cmd.target_id,army)) {
            const auto p=record->last_known_position; return V{p.x,p.y,p.z};
        }
        if(t && !t->destroyed() && (army<0 || t->army()==army || sim.is_ally(t->army(),army) ||
                                    sim.has_visual_intel(t,u32(army)))) return position(*t);
        if(t && t->is_unit() && !sim.interface_has(*t,army)) return {}; // aircraft give chase
        if(ground==V{}) return {};
        return ground;
    }
    CommandQueue::Order read(const sim::Unit& unit,const sim::UnitCommand& cmd) const {
        CommandQueue::Order out;
        // An order that no script and no player gave is its unit's alone.
        out.id=cmd.made ? cmd.made : 1ull<<63 | u64(unit.entity_id())<<32 | (cmd.queue_serial & 0xffffffff);
        const auto known=sim::describe_command(cmd);
        const auto at=!command_is_drawn(known.number) ? std::nullopt
                      : out.id==shown.dragged ? std::optional{shown.drag_to} : place(cmd);
        if(!at) return out;
        out.name=known.command;
        out.place=*at;
        out.ferry=cmd.type==sim::CommandType::Ferry;
        // Points of a patrol, places to shoot at, and guarding (exe 0x0082c011).
        out.goes_round=cmd.type==sim::CommandType::Patrol || cmd.type==sim::CommandType::Guard ||
                       (cmd.type==sim::CommandType::Attack && !cmd.target_id && !cmd.blip);
        return out;
    }
    /// The units whose orders are shown (exe 0x0082c2e0), and with a factory that stands still
    /// what it tells its products, from itself on.
    std::vector<CommandQueue> queues() const {
        std::vector<CommandQueue> out;
        for(const u32 id:sim.entity_registry().ordered_unit_ids()) {
            const auto* found=sim.entity_registry().find(id);
            if(!found || !found->is_unit() || found->destroyed() || found->is_killed() ||
               (army>=0 && found->army()!=army)) continue;
            const auto& e=*found;
            const auto& unit=static_cast<const sim::Unit&>(e);
            const bool factory=!unit.factory_orders().empty() && unit.has_category("FACTORY") &&
                               !unit.has_category("MOBILE");
            if((unit.command_queue().empty() && !factory) || unit.has_category("INSIGNIFICANTUNIT") ||
               unit.has_unit_state("BeingUpgraded")) continue;
            const auto add=[&](const auto& orders) {
                CommandQueue q{position(e),shown.selected && shown.selected->contains(id),{}};
                for(const auto& cmd:orders) q.orders.push_back(read(unit,cmd));
                out.push_back(std::move(q));
            };
            add(unit.command_queue());
            if(factory) add(unit.factory_orders());
        }
        return out;
    }
    std::set<u64> orders_of(u32 id) const {
        std::set<u64> out;
        const auto* e=id ? sim.entity_registry().find(id) : nullptr;
        if(!e || !e->is_unit() || e->destroyed()) return out;
        const auto& unit=static_cast<const sim::Unit&>(*e);
        for(const auto& cmd:unit.command_queue()) out.insert(read(unit,cmd).id);
        return out;
    }
};
bool import(lua_State* L,const char* path) {
    lua_getglobal(L,"import"); lua_pushstring(L,path);
    if(lua_pcall(L,1,1,0)!=0 || !lua_istable(L,-1)) { lua_pop(L,1); return false; }
    return true;
}
constexpr const char* vertex=R"glsl(
#version 450
layout(push_constant) uniform Push { mat4 vp; float phase; } pc;
layout(location=0) in vec3 p;
layout(location=1) in vec2 uv;
layout(location=2) in vec4 color;
layout(location=3) in float glow;
layout(location=0) out vec2 tex;
layout(location=1) out vec4 tint;
layout(location=2) out float bloom;
void main() { gl_Position=pc.vp*vec4(p,1); tex=vec2(uv.x-pc.phase,uv.y); tint=color; bloom=glow; }
)glsl";
constexpr const char* fragment=R"glsl(
#version 450
layout(set=0,binding=0) uniform sampler2D texSampler;
layout(location=0) in vec2 tex;
layout(location=1) in vec4 tint;
layout(location=2) in float bloom;
layout(location=0) out vec4 outColor;
void main() { outColor=texture(texSampler,tex)*tint; if(outColor.a<=0) discard; }
)glsl";
// The glow of a line (primbatcher.fx, CommandGlowPS): written into the alpha only, and whole or
// not at all.
constexpr const char* glow_fragment=R"glsl(
#version 450
layout(set=0,binding=0) uniform sampler2D texSampler;
layout(location=0) in vec2 tex;
layout(location=1) in vec4 tint;
layout(location=2) in float bloom;
layout(location=0) out vec4 outColor;
void main() { outColor=vec4(0,0,0,texture(texSampler,tex).a==0 ? 0 : bloom); }
)glsl";
}

CommandGraph graph_of_orders(const sim::SimState& sim,const RenderTransformInterpolator* transforms,
                             const ShownOrders& shown) {
    const OrderReader reader{sim,transforms,shown};
    return build_command_graph(reader.queues(),shown.under_mouse,reader.orders_of(shown.hovered),
                               int(ui::console_var_int("ui_CommandGraphMaxNodeUnits",1)));
}

u64 order_at(const CommandGraph& graph,const Camera& camera,const std::array<f32,16>& vp,
             f32 width,f32 height,f32 x,f32 y) {
    const f32 reach=f32(ui::console_var_float("ui_CommandClickScale",1));
    const f32 smallest=f32(ui::console_var_float("ui_MinWaypointSize",7));
    const f32 largest=f32(ui::console_var_float("ui_MaxWaypointSize",100));
    const auto pixels=camera.pixel_plane(std::max(width,1.f));
    f32 nearest=std::numeric_limits<f32>::infinity();
    u64 found=0;
    for(const auto& node:graph.nodes) {
        if(!node.name) continue;
        const V& p=node.place;
        const f32 w=vp[3]*p[0]+vp[7]*p[1]+vp[11]*p[2]+vp[15];
        if(!(w>0)) continue;
        const f32 sx=(vp[0]*p[0]+vp[4]*p[1]+vp[8]*p[2]+vp[12])/w;
        const f32 sy=(vp[1]*p[0]+vp[5]*p[1]+vp[9]*p[2]+vp[13])/w;
        const f32 pixel=std::max(lod_metric(pixels,p[0],p[1],p[2]),1e-6f);
        const f32 away=std::hypot((sx*.5f+.5f)*width-x,(sy*.5f+.5f)*height-y)
                       -(node.ferry ? .1f/pixel : 0); // 0x0082f646
        if(away<=reach*std::clamp(node.size/pixel,smallest,largest) &&
           (away<nearest || node.selected)) {
            nearest=away; found=node.order;
        }
    }
    return found;
}

void CommandRenderer::init(VkDevice device,VmaAllocator allocator,VkRenderPass pass,
                            VkDescriptorSetLayout textures) {
    auto vs=compile_glsl(device,vertex,"command.vert",true);
    auto fs=compile_glsl(device,fragment,"command.frag",false);
    auto gs=compile_glsl(device,glow_fragment,"command-glow.frag",false);
    VkVertexInputBindingDescription binding{0,sizeof(CommandVertex),VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription attrs[]={
        {0,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(CommandVertex,position)},
        {1,0,VK_FORMAT_R32G32_SFLOAT,offsetof(CommandVertex,uv)},
        {2,0,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(CommandVertex,color)},
        {3,0,VK_FORMAT_R32_SFLOAT,offsetof(CommandVertex,glow)}};
    if(vs && fs && gs) {
        base_=PipelineBuilder().set_shaders(vs,fs)
            .set_vertex_input(&binding,1,attrs,4).set_depth_test(false,false)
            .set_blend(true).set_color_write_mask(VK_COLOR_COMPONENT_R_BIT|
                VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT)
            .set_stencil_test(VK_COMPARE_OP_NOT_EQUAL,VK_STENCIL_OP_REPLACE,1)
            .set_cull_mode(VK_CULL_MODE_NONE,VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_push_constant(68).set_descriptor_set_layout(textures)
            .build(device,pass,&layout_);
        if(base_) glow_=PipelineBuilder().set_shaders(vs,gs)
            .set_vertex_input(&binding,1,attrs,4).set_depth_test(false,false)
            .set_blend(false).set_color_write_mask(VK_COLOR_COMPONENT_A_BIT)
            .set_cull_mode(VK_CULL_MODE_NONE,VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_push_constant(68).set_descriptor_set_layout(textures)
            .build_variant(device,pass,layout_);
        if(base_) waypoint_=PipelineBuilder().set_shaders(vs,fs)
            .set_vertex_input(&binding,1,attrs,4).set_depth_test(false,false)
            .set_blend(true).set_color_write_mask(VK_COLOR_COMPONENT_R_BIT|
                VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT)
            .set_cull_mode(VK_CULL_MODE_NONE,VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_push_constant(68).set_descriptor_set_layout(textures)
            .build_variant(device,pass,layout_);
    }
    if(vs) vkDestroyShaderModule(device,vs,nullptr);
    if(fs) vkDestroyShaderModule(device,fs,nullptr);
    if(gs) vkDestroyShaderModule(device,gs,nullptr);
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter=sampler.minFilter=VK_FILTER_LINEAR;
    sampler.mipmapMode=VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler.addressModeU=VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler.addressModeV=sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.maxLod=VK_LOD_CLAMP_NONE;
    vkCreateSampler(device,&sampler,nullptr,&wrap_);
    sampler.addressModeU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    vkCreateSampler(device,&sampler,nullptr,&clamp_);
    allocator_=allocator;
}

/// The frame that last drew from `buffer` is over: the renderer has waited for it.
bool CommandRenderer::make_room(Buffer& buffer,size_t vertices) {
    if(vertices<=buffer.capacity) return true;
    if(buffer.buffer.buffer) vmaDestroyBuffer(allocator_,buffer.buffer.buffer,buffer.buffer.allocation);
    buffer={};
    const size_t capacity=std::bit_ceil(std::max<size_t>(vertices,1u<<16));
    VkBufferCreateInfo wanted{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    wanted.size=capacity*sizeof(CommandVertex);
    wanted.usage=VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    VmaAllocationCreateInfo allocation{};
    allocation.usage=VMA_MEMORY_USAGE_CPU_TO_GPU;
    allocation.flags=VMA_ALLOCATION_CREATE_MAPPED_BIT;
    allocation.requiredFlags=VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VmaAllocationInfo info{};
    if(vmaCreateBuffer(allocator_,&wanted,&allocation,&buffer.buffer.buffer,&buffer.buffer.allocation,
                       &info)!=VK_SUCCESS || !info.pMappedData) {
        if(warned_.insert("memory").second) spdlog::warn("[command-739] no memory for {} vertices",capacity);
        if(buffer.buffer.buffer) vmaDestroyBuffer(allocator_,buffer.buffer.buffer,buffer.buffer.allocation);
        buffer={};
        return false;
    }
    buffer.mapped=info.pMappedData;
    buffer.capacity=capacity;
    return true;
}

void CommandRenderer::update(lua_State* L,const Camera& camera,const CommandGraphView& view,
                             TextureCache& cache,f32 dt,u32 frame) {
    marks_.clear(); batches_.clear(); segments_=0; time_+=dt; ++frames_;
    if(!L || !view.graph || !view.height) return;
    const int top=lua_gettop(L);
    if(!import(L,"/lua/ui/game/commandgraphparams.lua")) return;
    lua_pushstring(L,"CommandGraphParams"); lua_gettable(L,-2);
    const int params=lua_gettop(L);
    if(!lua_istable(L,params) || !import(L,"/lua/ui/game/commandwaypoint.lua")) {
        lua_settop(L,top); return;
    }
    const int waypoint=lua_gettop(L);
    const auto& graph=*view.graph;

    using Style=std::pair<std::string,CommandLook>;
    std::map<Style,CommandStyle> styles;
    std::map<Style,std::optional<std::pair<CommandStyle,f32>>> marks; // read once a frame
    std::map<unsigned,f32> widths;
    const f32 scale=f32(ui::console_var_float("ui_WaypointLineScale",1));
    const f32 smoothness=f32(ui::console_var_float("ui_CurveSmoothness",35));
    const unsigned divisions=unsigned(std::clamp(ui::console_var_int("ui_CurveSegments",32),1LL,1024LL));
    const f32 smallest=f32(ui::console_var_float("ui_MinWaypointSize",7));
    const f32 largest=f32(ui::console_var_float("ui_MaxWaypointSize",100));
    const auto pixels=camera.pixel_plane(f32(std::max(view.width,1u)));
    const auto pixel_world=[&](const V& p) {
        return lod_metric(pixels,p[0],p[1],p[2]);
    };
    const auto descriptors=[&](const auto* texture) -> const auto& {
        auto [entry,inserted]=descriptors_.try_emplace(texture->descriptor_set);
        if(inserted) entry->second={cache.descriptor_with_sampler(texture,wrap_),
                                   cache.descriptor_with_sampler(texture,clamp_)};
        return entry->second;
    };
    // The marks, apart from the lines.
    for(const auto& node:graph.nodes) {
        if(!node.name) continue;
        const f32 pixel=pixel_world(node.place);
        const auto [mark,first]=marks.try_emplace({std::string("UNITCOMMAND_")+node.name,node.look});
        if(first) {
            CommandStyle read; f32 scale_of_mark=0;
            if(read_waypoint_style(L,params,mark->first.first.c_str(),unsigned(node.look),read,scale_of_mark))
                mark->second.emplace(std::move(read),scale_of_mark);
        }
        if(!mark->second) continue;
        const auto& [style,marker_scale]=*mark->second;
        const auto* texture=cache.get(style.texture);
        if(!texture) continue;
        auto mesh=command_waypoint(node.place,
            command_waypoint_extent(pixel,node.size,marker_scale,smallest,largest),style);
        batches_.push_back({descriptors(texture).second,VK_NULL_HANDLE,
                           u32(marks_.size()),u32(mesh.size()),0,true});
        marks_.insert(marks_.end(),mesh.begin(),mesh.end());
    }
    const size_t before=batches_.size();
    u32 built=0;
    size_t end=0; // of the lines so far, in ribbons_
    for(const auto& edge:graph.edges) {
        const auto &from=graph.nodes[edge.from], &to=graph.nodes[edge.to];
        const auto name=std::string("UNITCOMMAND_")+to.name;
        auto style=styles.find({name,edge.look});
        if(style==styles.end()) {
            CommandStyle read;
            if(!read_command_style(L,params,name.c_str(),unsigned(edge.look),read)) {
                if(warned_.insert(name).second) spdlog::warn("[command-739] missing authored style {}",name);
                continue;
            }
            style=styles.emplace(Style{name,edge.look},std::move(read)).first;
        }
        if(!widths.count(edge.units)) {
            f32 width=0;
            if(!read_command_width(L,waypoint,edge.units,width)) continue;
            widths[edge.units]=width;
        }
        const auto* texture=cache.get(style->second.texture);
        if(!texture) continue; // no white rectangle while an authored texture loads
        const f32 pixel_from=pixel_world(from.place), pixel_to=pixel_world(to.place);
        auto width=command_line_width(pixel_from,pixel_to,widths.at(edge.units),scale);
        // So many a frame get their exact width while the view is zoomed.
        if(segments_<lines_.size())
            width=kept_line_width(width,lines_[segments_].shape.width,std::min(pixel_from,pixel_to),built<500);
        Line::Shape shape{from.place,to.place,from.direction,to.direction,
                          width,smoothness,divisions,style->second};
        if(segments_==lines_.size()) lines_.emplace_back();
        auto& line=lines_[segments_++];
        if(!line.built || line.first!=end || line.shape!=shape) {
            const auto ribbon=command_ribbon(shape.from,shape.to,shape.leaves,shape.arrives,
                                             width,divisions,smoothness,shape.style,0);
            line={std::move(shape),u32(end),u32(ribbon.size()),frames_};
            ribbons_.resize(std::max(ribbons_.size(),end+ribbon.size()));
            std::copy(ribbon.begin(),ribbon.end(),ribbons_.begin()+std::ptrdiff_t(end));
            ++built;
        }
        end+=line.count;
        const auto& sets=descriptors(texture);
        const f32 moved=time_*line.shape.style.rate, phase=moved-std::floor(moved);
        if(auto* last=batches_.size()>before ? &batches_.back() : nullptr;
           last && last->base==sets.first && last->glow==sets.second && last->phase==phase)
            last->count+=line.count;
        else batches_.push_back({sets.first,sets.second,line.first,line.count,phase});
    }
    lines_.resize(segments_);
    ribbons_.resize(end);
    lua_settop(L,top);
    auto& buffer=buffers_[frame];
    if(!make_room(buffer,ribbons_.size()+marks_.size())) { batches_.clear(); return; }
    static const bool graph_trace = std::getenv("OSC_COMMAND_GRAPH_TRACE") != nullptr;
    if(graph_trace) {
        std::string population;
        for(const auto& [style,_]:styles) population+=style.first+",";
        const auto signature=std::to_string(segments_)+"/"+std::to_string(graph.edges.size())+":"+population;
        if(warned_.insert("trace:"+signature).second)
            spdlog::info("[command-739] resolved-segments={}/{} styles={}",segments_,graph.edges.size(),population);
        if(segments_ && !built && warned_.insert("still:"+signature).second)
            spdlog::info("[command-739] none built of {}",segments_);
    }
    auto* into=static_cast<CommandVertex*>(buffer.mapped);
    for(const auto& line:lines_)
        if(line.built>buffer.written)
            std::copy_n(ribbons_.begin()+line.first,line.count,into+line.first);
    buffer.written=frames_;
    std::copy(marks_.begin(),marks_.end(),into+ribbons_.size());
}

void CommandRenderer::render(VkCommandBuffer cmd,const std::array<f32,16>& vp,
                              u32 width,u32 height,u32 frame) {
    if(!base_ || !glow_ || batches_.empty()) return;
    // The lines need a stencil of their own. The fog is done with it by now, and the depth
    // stays.
    VkClearAttachment clear{}; clear.aspectMask=VK_IMAGE_ASPECT_STENCIL_BIT;
    VkClearRect rect{{{0,0},{width,height}},0,1};
    vkCmdClearAttachments(cmd,1,&clear,1,&rect);
    vkCmdSetStencilReference(cmd,VK_STENCIL_FACE_FRONT_AND_BACK,1);
    const VkDeviceSize offset=0;
    vkCmdBindVertexBuffers(cmd,0,1,&buffers_[frame].buffer.buffer,&offset);
    vkCmdPushConstants(cmd,layout_,VK_SHADER_STAGE_VERTEX_BIT,0,64,vp.data());
    for(bool glow:{false,true}) {
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,glow?glow_:base_);
        for(const auto& batch:batches_) {
            if(batch.waypoint) continue;
            const auto ds=glow?batch.glow:batch.base;
            vkCmdPushConstants(cmd,layout_,VK_SHADER_STAGE_VERTEX_BIT,64,4,&batch.phase);
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout_,0,1,&ds,0,nullptr);
            cmd_draw(cmd,batch.count,1,batch.first,0);
        }
    }
    // The marks come after the lines, as in retail (Moho 0x103f19cb). Their texture is not
    // repeated.
    if(waypoint_) {
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,waypoint_);
        const f32 still=0;
        vkCmdPushConstants(cmd,layout_,VK_SHADER_STAGE_VERTEX_BIT,64,4,&still);
        const u32 marks_begin=u32(ribbons_.size());
        for(const auto& batch:batches_) if(batch.waypoint) {
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout_,0,1,&batch.base,0,nullptr);
            cmd_draw(cmd,batch.count,1,marks_begin+batch.first,0);
        }
    }
}
void CommandRenderer::give_back() {
    for(auto& b:buffers_) {
        if(b.buffer.buffer) vmaDestroyBuffer(allocator_,b.buffer.buffer,b.buffer.allocation);
        b={};
    }
    batches_={}; lines_={}; ribbons_={}; marks_={};
    segments_=0;
}
void CommandRenderer::destroy(VkDevice device,VmaAllocator) {
    give_back();
    if(base_) vkDestroyPipeline(device,base_,nullptr);
    if(glow_) vkDestroyPipeline(device,glow_,nullptr);
    if(waypoint_) vkDestroyPipeline(device,waypoint_,nullptr);
    if(layout_) vkDestroyPipelineLayout(device,layout_,nullptr);
    if(wrap_) vkDestroySampler(device,wrap_,nullptr);
    if(clamp_) vkDestroySampler(device,clamp_,nullptr);
}
}
