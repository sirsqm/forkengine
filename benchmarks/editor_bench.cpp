// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/editor/EditorContext.h"
#include "fe/editor/OperationCommand.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>

int main(int argc, char** argv) {
    const int count = argc > 1 ? std::max(1, std::atoi(argv[1])) : 10000;
    fe::editor::EditorContext editor;
    for (int i = 0; i < count; ++i)
        static_cast<void>(editor.scene().create_node("Object"));
    const auto start = std::chrono::steady_clock::now();
    editor.refresh_hierarchy();
    const auto rebuilt = std::chrono::steady_clock::now();
    const auto id = editor.scene().roots().front()->id();
    for (int i = 0; i < 1000; ++i) {
        fe::serialization::Operation op;
        op.kind = fe::serialization::OperationKind::SetTransform;
        op.node_id = id;
        op.path = {"position"};
        op.transform_value.x = static_cast<float>(i);
        static_cast<void>(editor.execute(std::make_unique<fe::editor::OperationCommand>(std::move(op))));
    }
    const auto edited = std::chrono::steady_clock::now();
    auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    std::printf("nodes=%d hierarchy_ms=%.3f 1000_transform_edits_ms=%.3f\n", count, ms(start, rebuilt),
                ms(rebuilt, edited));
}
