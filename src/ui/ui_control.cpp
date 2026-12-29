#include "ui/ui_control.hpp"
#include "video/video_decoder.hpp"

#include <algorithm>

namespace osc::ui {

// Here, where VideoDecoder is a complete type.
UIControl::~UIControl() = default;

void UIControl::set_parent(UIControl* p) {
    if (parent_ == p) return;
    if (parent_) parent_->remove_child(this);
    parent_ = p;
    if (parent_) parent_->add_child(this);
}

void UIControl::add_child(UIControl* c) {
    if (std::find(children_.begin(), children_.end(), c) == children_.end())
        children_.push_back(c);
}

void UIControl::remove_child(UIControl* c) {
    children_.erase(
        std::remove(children_.begin(), children_.end(), c),
        children_.end());
}

void UIControl::clear_children() {
    for (auto* c : children_)
        c->parent_ = nullptr;
    children_.clear();
}

u32 UIControlRegistry::create() {
    auto ctrl = std::make_unique<UIControl>();
    u32 id = next_id_++;
    ctrl->set_control_id(id);
    controls_.push_back(std::move(ctrl));
    return id;
}

u32 UIControlRegistry::add(std::unique_ptr<UIControl> ctrl) {
    u32 id = next_id_++;
    ctrl->set_control_id(id);
    controls_.push_back(std::move(ctrl));
    return id;
}

void UIControlRegistry::forget(const UIControl* c) {
    if (keyboard_focus_ == c) keyboard_focus_ = nullptr;
    if (world_cursor_.view == c) world_cursor_.view = nullptr;
    std::erase(world_views_, c);
    // It must not capture any longer.
    input_capture_stack_.erase(
        std::remove(input_capture_stack_.begin(), input_capture_stack_.end(),
                    c),
        input_capture_stack_.end());
}

UIControl* UIControlRegistry::get(u32 id) {
    for (auto& c : controls_) {
        if (c && c->control_id() == id && !c->destroyed())
            return c.get();
    }
    return nullptr;
}

void UIControlRegistry::destroy(u32 id) {
    for (auto& c : controls_) {
        if (c && c->control_id() == id) {
            c->mark_destroyed();
            has_pending_delete_ = true;
            forget(c.get());
            return;
        }
    }
}

void UIControlRegistry::remove_input_capture(UIControl* c) {
    // The last one that was added.
    for (auto it = input_capture_stack_.rbegin();
         it != input_capture_stack_.rend(); ++it) {
        if (*it == c) {
            input_capture_stack_.erase(std::next(it).base());
            return;
        }
    }
}

UIControl* UIControlRegistry::input_capture_top() {
    while (!input_capture_stack_.empty() &&
           (!input_capture_stack_.back() ||
            input_capture_stack_.back()->destroyed()))
        input_capture_stack_.pop_back();
    return input_capture_stack_.empty() ? nullptr
                                        : input_capture_stack_.back();
}

void UIControlRegistry::purge_deleted() {
    if (!has_pending_delete_) return;

    // First all are taken out of the tree, while every pointer is still good.
    for (auto& c : controls_) {
        if (c && c->destroyed()) {
            c->set_parent(nullptr);
            c->clear_children();
            // Tests mark controls without destroy().
            forget(c.get());
        }
    }

    // Then they are freed.
    controls_.erase(
        std::remove_if(controls_.begin(), controls_.end(),
                       [](const std::unique_ptr<UIControl>& c) {
                           return c && c->destroyed();
                       }),
        controls_.end());

    has_pending_delete_ = false;
}

u32 UIControlRegistry::count() const {
    u32 n = 0;
    for (auto& c : controls_) {
        if (c && !c->destroyed()) n++;
    }
    return n;
}

} // namespace osc::ui
