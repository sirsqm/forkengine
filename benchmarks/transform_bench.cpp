// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/scene/Node.h"
#include "fe/scene/Scene.h"

#include <chrono>
#include <cstdio>

int main() {
    for (const int depth : {1, 16, 64, 256}) {
        fe::Scene scene;
        fe::Node* node = scene.create_node("Root");
        for (int i = 1; i < depth; ++i) {
            node = node->create_child<fe::Node>("Child");
        }
        constexpr int queries = 10000;
        const auto start = std::chrono::steady_clock::now();
        float checksum = 0.0f;
        for (int i = 0; i < queries; ++i) {
            // Vary the local transform so the compiler cannot hoist the query.
            node->transform().position.x = static_cast<float>(i);
            checksum += node->world_matrix().at(0, 3);
        }
        const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start);
        std::printf("depth=%d queries=%d ms=%.3f checksum=%.1f\n", depth, queries, elapsed.count(),
                    static_cast<double>(checksum));
    }
}
