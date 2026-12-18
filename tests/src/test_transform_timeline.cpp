// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/anim/TransformTimeline.h"
#include <doctest/doctest.h>

TEST_CASE("Transform timeline sorts, replaces, samples and round trips") {
    fe::anim::TransformTimeline timeline;
    fe::Transform end;
    end.position.x = 8.0f;
    timeline.add({2.0f, end});
    timeline.add({0.0f, {}});
    end.position.x = 10.0f;
    timeline.add({2.0f, end});
    CHECK(timeline.keys().size() == 2);
    CHECK(timeline.sample(1.0f).position.x == doctest::Approx(5.0f));
    auto parsed = fe::anim::TransformTimeline::parse(timeline.serialize());
    REQUIRE(static_cast<bool>(parsed));
    CHECK(parsed.value().sample(3.0f).position.x == doctest::Approx(10.0f));
    CHECK_FALSE(static_cast<bool>(fe::anim::TransformTimeline::parse("[{}]")));
    CHECK_FALSE(static_cast<bool>(fe::anim::TransformTimeline::parse("invalid")));
}
