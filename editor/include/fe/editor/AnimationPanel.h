// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once

#include "fe/anim/TransformTimeline.h"
#include "fe/core/Uuid.h"
#include "fe/editor/Panel.h"

namespace fe::editor {

class AnimationPanel final : public Panel {
public:
    [[nodiscard]] const char* name() const noexcept override { return "Animation"; }
    void draw(EditorContext& context) override;

private:
    Uuid node_{};
    std::string loaded_;
    anim::TransformTimeline timeline_;
    f32 time_ = 0.0f;
    bool playing_ = false;
    bool preview_ = false;
};

} // namespace fe::editor
