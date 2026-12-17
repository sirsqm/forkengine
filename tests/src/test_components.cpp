// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include <doctest/doctest.h>

#include "fe/scene/Camera2D.h"
#include "fe/scene/Component.h"
#include "fe/scene/Node.h"
#include "fe/scene/Scene.h"
#include "fe/scene/Sprite2D.h"

#include <cmath>

using namespace fe;

namespace {

// A component used to observe attach/detach ordering in the tests below. The
// counters live outside the component because removal destroys it; reading a
// member of a removed component would be a use-after-free.
class LifecycleProbe final : public Component {
public:
    static constexpr const char* kTypeName = "LifecycleProbe";

    struct Counters {
        int attach = 0;
        int detach = 0;
    };

    explicit LifecycleProbe(Counters& counters) : counters_(&counters) {}

    [[nodiscard]] const char* type_name() const noexcept override { return kTypeName; }

    // Widened to public so the test can observe the counts directly; the base
    // class hooks stay protected.
    void on_attach(Node&) override { ++counters_->attach; }
    void on_detach(Node&) override { ++counters_->detach; }

private:
    Counters* counters_;
};

} // namespace

TEST_CASE("a node can hold and retrieve components by type") {
    Scene scene;
    Node* node = scene.create_node("Entity");

    auto* sprite = node->add_component<Sprite2D>();
    auto* camera = node->add_component<Camera2D>();
    REQUIRE(sprite != nullptr);
    REQUIRE(camera != nullptr);

    CHECK(node->component_count() == 2);
    CHECK((node->get_component<Sprite2D>() == sprite));
    CHECK((node->get_component<Camera2D>() == camera));
    CHECK(node->get_component<LifecycleProbe>() == nullptr);
}

TEST_CASE("a component knows its owning node") {
    Scene scene;
    Node* node = scene.create_node("Entity");
    auto* sprite = node->add_component<Sprite2D>();
    CHECK((sprite->node() == node));
}

TEST_CASE("adding a component to a node already in a scene fires on_attach") {
    Scene scene;
    Node* node = scene.create_node("Entity");

    LifecycleProbe::Counters counters;
    node->add_component<LifecycleProbe>(counters);
    // The node was already attached, so the component must be told immediately.
    CHECK(counters.attach == 1);
    CHECK(counters.detach == 0);
}

TEST_CASE("a component added before the node is attached fires on_attach later") {
    // Build a child, detach it (so it has no scene), add the component, then
    // reattach it.
    Scene scene;
    Node* parent = scene.create_node("Parent");
    auto detached = parent->remove_child(parent->create_child<Node>("Child"));
    REQUIRE(detached != nullptr);

    LifecycleProbe::Counters counters;
    detached->add_component<LifecycleProbe>(counters);
    CHECK(counters.attach == 0);

    parent->add_child(std::move(detached));
    CHECK(counters.attach == 1);
}

TEST_CASE("removing a component fires on_detach and clears the link") {
    Scene scene;
    Node* node = scene.create_node("Entity");
    LifecycleProbe::Counters counters;
    node->add_component<LifecycleProbe>(counters);

    CHECK(node->remove_component<LifecycleProbe>());
    CHECK(counters.detach == 1);
    CHECK(node->get_component<LifecycleProbe>() == nullptr);
    CHECK_FALSE(node->remove_component<LifecycleProbe>());
}

TEST_CASE("detaching a node from the scene detaches its components") {
    Scene scene;
    Node* root = scene.create_node("Root");
    LifecycleProbe::Counters counters;
    root->add_component<LifecycleProbe>(counters);
    CHECK(counters.attach == 1);

    // remove_root() hands ownership back; keep the node alive through the
    // assertions that follow.
    auto removed = scene.remove_root(root);
    CHECK(counters.detach == 1);
    CHECK(removed != nullptr);
}

TEST_CASE("a camera builds a view-projection matrix centred on its node") {
    Scene scene;
    Node* node = scene.create_node("Camera");
    auto* camera = node->add_component<Camera2D>();
    node->transform().position = Vec3{100.0f, 50.0f, 0.0f};

    const Mat4 view_projection = camera->view_projection(800, 600);

    // The camera's own world position must map to the centre of clip space.
    const Vec3 centre = transform_point(view_projection, Vec3{100.0f, 50.0f, 0.0f});
    CHECK(centre.x == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(centre.y == doctest::Approx(0.0f).epsilon(1e-4));

    // A point 400 units to the right (half the viewport at zoom 1) is the right
    // edge of the view.
    const Vec3 right_edge = transform_point(view_projection, Vec3{500.0f, 50.0f, 0.0f});
    CHECK(right_edge.x == doctest::Approx(1.0f).epsilon(1e-4));
}

TEST_CASE("a bounded camera keeps its visible box inside the bounds") {
    Scene scene;
    Node* node = scene.create_node("Camera");
    auto* camera = node->add_component<Camera2D>();

    // An 800x600 view at zoom 1 spans 400 world units each way, so a target
    // outside a 1000x1000 level would show the void beyond its edge.
    constexpr f32 kHalfWidth = 400.0f;
    constexpr f32 kHalfHeight = 300.0f;
    camera->bounds_min = Vec2{0.0f, 0.0f};
    camera->bounds_size = Vec2{1000.0f, 1000.0f};

    const auto centre_of = [](const Mat4& view_projection) {
        return Vec2{-view_projection.m[12] * kHalfWidth, -view_projection.m[13] * kHalfHeight};
    };

    node->transform().position = Vec3{-500.0f, 5000.0f, 0.0f};
    const Vec2 clamped = centre_of(camera->view_projection(800, 600));
    CHECK(clamped.x - kHalfWidth >= doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(clamped.x + kHalfWidth <= doctest::Approx(1000.0f).epsilon(1e-4));
    CHECK(clamped.y - kHalfHeight >= doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(clamped.y + kHalfHeight <= doctest::Approx(1000.0f).epsilon(1e-4));

    // A target already inside the bounds is untouched.
    node->transform().position = Vec3{500.0f, 400.0f, 0.0f};
    const Vec2 inside = centre_of(camera->view_projection(800, 600));
    CHECK(inside.x == doctest::Approx(500.0f).epsilon(1e-4));
    CHECK(inside.y == doctest::Approx(400.0f).epsilon(1e-4));

    // Unset bounds leave the same out-of-bounds target alone.
    camera->bounds_size = Vec2{};
    node->transform().position = Vec3{-500.0f, 5000.0f, 0.0f};
    const Vec2 unbounded = centre_of(camera->view_projection(800, 600));
    CHECK(unbounded.x == doctest::Approx(-500.0f).epsilon(1e-4));
    CHECK(unbounded.y == doctest::Approx(5000.0f).epsilon(1e-4));

    // A visible box larger than the bounds cannot fit; it centres on them.
    camera->bounds_size = Vec2{100.0f, 100.0f};
    const Vec2 oversized = centre_of(camera->view_projection(800, 600));
    CHECK(oversized.x == doctest::Approx(50.0f).epsilon(1e-4));
    CHECK(oversized.y == doctest::Approx(50.0f).epsilon(1e-4));
}

TEST_CASE("a snapping camera lands its view translation on whole pixels") {
    Scene scene;
    Node* node = scene.create_node("Camera");
    auto* camera = node->add_component<Camera2D>();
    camera->zoom = 2.0f;
    node->transform().position = Vec3{10.37f, 5.62f, 0.0f};

    // The combined matrix maps world to clip space, so its translation column is
    // the camera offset in clip units; multiplying by half the viewport turns it
    // back into pixels.
    constexpr f32 kHalfWidth = 160.0f;
    constexpr f32 kHalfHeight = 90.0f;

    // Off by default: the sub-pixel position reaches the matrix unchanged.
    CHECK_FALSE(camera->snap_to_pixel);
    const Mat4 smooth = camera->view_projection(320, 180);
    CHECK((smooth.m[12] * kHalfWidth) == doctest::Approx(-20.74f).epsilon(1e-4));

    camera->snap_to_pixel = true;
    const Mat4 snapped = camera->view_projection(320, 180);

    // The view translation, expressed in pixels, is a whole number: 10.37 * 2 =
    // 20.74 rounds to 21, so the camera lands on the pixel grid.
    const f32 x_pixels = snapped.m[12] * kHalfWidth;
    const f32 y_pixels = snapped.m[13] * kHalfHeight;
    CHECK(x_pixels == doctest::Approx(std::round(x_pixels)).epsilon(1e-4));
    CHECK(y_pixels == doctest::Approx(std::round(y_pixels)).epsilon(1e-4));
    CHECK(x_pixels == doctest::Approx(-21.0f).epsilon(1e-4));
    CHECK(y_pixels == doctest::Approx(-11.0f).epsilon(1e-4));
    // Snapping moves the view by less than half a pixel, so the scene does not
    // jump; it only stops shimmering.
    CHECK(std::abs(x_pixels - (-20.74f)) <= 0.5f + 1e-4f);
}

TEST_CASE("a shaken camera offsets the view but never its node") {
    Scene scene;
    Node* node = scene.create_node("Camera");
    auto* camera = node->add_component<Camera2D>();
    node->transform().position = Vec3{100.0f, 50.0f, 0.0f};

    const Mat4 calm = camera->view_projection(800, 600);

    camera->shake_magnitude = 10.0f;
    camera->add_trauma(0.75f);
    camera->add_trauma(0.75f);
    REQUIRE(camera->shake_trauma == doctest::Approx(1.0f));

    const Vec2 offset = camera->shake_offset();
    CHECK(std::abs(offset.x) + std::abs(offset.y) > 0.0f);

    // The view translation moves by the shake offset: at zoom 1 one world unit
    // is 2 / viewport of clip space.
    const Mat4 shaken = camera->view_projection(800, 600);
    CHECK(shaken.m[12] == doctest::Approx(calm.m[12] - offset.x * 2.0f / 800.0f).epsilon(1e-4));
    CHECK(shaken.m[13] == doctest::Approx(calm.m[13] - offset.y * 2.0f / 600.0f).epsilon(1e-4));

    // The node's own transform, and so anything parented to it, is untouched.
    CHECK(node->transform().position.x == doctest::Approx(100.0f));
    CHECK(node->transform().position.y == doctest::Approx(50.0f));
    const Vec3 centre = transform_point(node->world_matrix(), Vec3{});
    CHECK(centre.x == doctest::Approx(100.0f));
    CHECK(centre.y == doctest::Approx(50.0f));

    // The offset is a function of the trauma, so asking twice gives the same one.
    CHECK(camera->shake_offset().x == offset.x);
    CHECK(camera->shake_offset().y == offset.y);
}

TEST_CASE("an exhausted shake reproduces the unshaken view exactly") {
    Scene scene;
    Node* node = scene.create_node("Camera");
    auto* camera = node->add_component<Camera2D>();
    node->transform().position = Vec3{3.5f, -2.0f, 0.0f};

    const Mat4 calm = camera->view_projection(640, 360);

    camera->shake_magnitude = 8.0f;
    camera->shake_decay = 2.0f;
    camera->add_trauma(0.5f);
    const Vec2 half = camera->shake_offset();

    camera->shake_trauma = 1.0f;
    const Vec2 full = camera->shake_offset();
    // The envelope shrinks with the remaining trauma.
    CHECK(std::abs(half.x) + std::abs(half.y) < std::abs(full.x) + std::abs(full.y));

    // 0.5 trauma at 2 trauma/s is gone after a quarter second.
    camera->shake_trauma = 0.5f;
    camera->decay_shake(0.25f);
    CHECK(camera->shake_trauma == 0.0f);
    CHECK(camera->shake_offset().x == 0.0f);
    CHECK(camera->shake_offset().y == 0.0f);

    const Mat4 exhausted = camera->view_projection(640, 360);
    for (int i = 0; i < 16; ++i) {
        CHECK(exhausted.m[i] == calm.m[i]);
    }
}

TEST_CASE("zooming in narrows the visible world extent") {
    Scene scene;
    Node* node = scene.create_node("Camera");
    auto* camera = node->add_component<Camera2D>();
    camera->zoom = 2.0f;

    const Mat4 view_projection = camera->view_projection(800, 600);
    // At zoom 2, the half-width is 800/2/2 = 200 world units, so world x=200 is
    // the right edge of the view.
    const Vec3 right_edge = transform_point(view_projection, Vec3{200.0f, 0.0f, 0.0f});
    CHECK(right_edge.x == doctest::Approx(1.0f).epsilon(1e-4));
}

TEST_CASE("camera zoom limits clamp a request to the nearest bound") {
    Scene scene;
    Node* node = scene.create_node("Camera");
    auto* camera = node->add_component<Camera2D>();

    // With both limits unset the authored zoom is accepted unchanged, which is
    // the behaviour every existing camera had.
    camera->set_zoom(7.5f);
    CHECK(camera->zoom == doctest::Approx(7.5f));
    camera->zoom = 12.0f;
    CHECK(camera->clamped_zoom() == doctest::Approx(12.0f));

    camera->min_zoom = 0.5f;
    camera->max_zoom = 4.0f;

    camera->set_zoom(0.0f);
    CHECK(camera->zoom == doctest::Approx(0.5f));
    camera->set_zoom(-3.0f);
    CHECK(camera->zoom == doctest::Approx(0.5f));
    camera->set_zoom(9.0f);
    CHECK(camera->zoom == doctest::Approx(4.0f));
    camera->set_zoom(2.0f);
    CHECK(camera->zoom == doctest::Approx(2.0f));

    // The clamped zoom is what the view-projection matrix is built from, even
    // when a script writes the field directly instead of going through the
    // setter. At the minimum 0.5 the half-width is 800 / 0.5 / 2 = 800 world
    // units, so world x=800 lands on the right edge.
    camera->zoom = 0.0f;
    const Mat4 view_projection = camera->view_projection(800, 600);
    const Vec3 right_edge = transform_point(view_projection, Vec3{800.0f, 0.0f, 0.0f});
    CHECK(right_edge.x == doctest::Approx(1.0f).epsilon(1e-4));

    // A single bound leaves the other side alone.
    camera->min_zoom = 0.0f;
    camera->max_zoom = 3.0f;
    camera->set_zoom(0.25f);
    CHECK(camera->zoom == doctest::Approx(0.25f));
    camera->set_zoom(10.0f);
    CHECK(camera->zoom == doctest::Approx(3.0f));
}

TEST_CASE("a reference box is fitted into the viewport, so its edges stay visible") {
    Scene scene;
    Node* node = scene.create_node("Camera");
    auto* camera = node->add_component<Camera2D>();
    camera->reference_width = 1600.0f;
    camera->reference_height = 1000.0f;

    // A viewport smaller than the reference box on both axes. The box is scaled
    // down to fit, so its right and top edges land inside the view rather than
    // outside it.
    const Mat4 view_projection = camera->view_projection(800, 500);
    const Vec3 right_edge = transform_point(view_projection, Vec3{800.0f, 0.0f, 0.0f});
    const Vec3 top_edge = transform_point(view_projection, Vec3{0.0f, 500.0f, 0.0f});
    CHECK(right_edge.x == doctest::Approx(1.0f).epsilon(1e-4));
    CHECK(top_edge.y == doctest::Approx(1.0f).epsilon(1e-4));
}

TEST_CASE("fitting a reference box keeps its aspect, letterboxing the extra viewport") {
    Scene scene;
    Node* node = scene.create_node("Camera");
    auto* camera = node->add_component<Camera2D>();
    camera->reference_width = 1600.0f;
    camera->reference_height = 1000.0f;

    // A viewport wider than the box's aspect: the box fits by height, so its top
    // edge is exactly the top of the view and its right edge falls short of the
    // right edge. That shortfall is the letterbox, and it proves the fit is
    // uniform (no stretch) rather than per-axis.
    const Mat4 view_projection = camera->view_projection(1600, 500);
    const Vec3 top_edge = transform_point(view_projection, Vec3{0.0f, 500.0f, 0.0f});
    CHECK(top_edge.y == doctest::Approx(1.0f).epsilon(1e-4));

    const Vec3 right_edge = transform_point(view_projection, Vec3{800.0f, 0.0f, 0.0f});
    CHECK(right_edge.x < 1.0f);
    CHECK(right_edge.x == doctest::Approx(0.5f).epsilon(1e-4));
}

TEST_CASE("zoom multiplies the reference-box fit") {
    Scene scene;
    Node* node = scene.create_node("Camera");
    auto* camera = node->add_component<Camera2D>();
    camera->reference_width = 800.0f;
    camera->reference_height = 600.0f;
    camera->zoom = 2.0f;

    // The box already fills the viewport at zoom 1, so at zoom 2 only half of it
    // is visible: world x=200 (a quarter of the box width) is the right edge.
    const Mat4 view_projection = camera->view_projection(800, 600);
    const Vec3 quarter = transform_point(view_projection, Vec3{200.0f, 0.0f, 0.0f});
    CHECK(quarter.x == doctest::Approx(1.0f).epsilon(1e-4));
}

TEST_CASE("a camera with no reference box shows viewport_size world units") {
    Scene scene;
    Node* node = scene.create_node("Camera");
    auto* camera = node->add_component<Camera2D>();

    // The default is unchanged: no fit, so the visible extent is the viewport
    // size in world units. This is the behaviour the fit must not disturb.
    const Mat4 view_projection = camera->view_projection(800, 600);
    const Vec3 right_edge = transform_point(view_projection, Vec3{400.0f, 0.0f, 0.0f});
    CHECK(right_edge.x == doctest::Approx(1.0f).epsilon(1e-4));
}
