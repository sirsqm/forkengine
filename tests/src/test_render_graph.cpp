// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
//
// Render-graph seam tests (ADR-0100). The graph is a pure value -- it holds no
// GPU state and touches no device -- so these run headlessly and assert on the
// run order, the cycle refusal, and the per-pass profiler scope.

#include <doctest/doctest.h>

#include "fe/core/Profiler.h"
#include "fe/render/RenderGraph.h"
#include "fe/rhi/Device.h"
#include "fe/rhi/Resources.h"

#include <memory>
#include <string>
#include <vector>

using namespace fe;
using render::RenderGraph;

namespace {

// Runs a graph, recording the pass names in the order they were invoked.
std::vector<std::string> run_order(RenderGraph& graph) {
    std::vector<std::string> visited;
    const Error error = graph.run([&](std::string_view name) {
        visited.emplace_back(name);
        return Error::none();
    });
    CHECK_FALSE(error);
    return visited;
}

} // namespace

TEST_CASE("an unconstrained graph runs in declaration order") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("shadow").ok());
    REQUIRE(graph.add_pass("main").ok());
    REQUIRE(graph.add_pass("post").ok());

    CHECK(run_order(graph) == std::vector<std::string>{"shadow", "main", "post"});
}

TEST_CASE("a dependency reorders passes ahead of their dependents") {
    RenderGraph graph;
    // Declared out of order: post first, but it depends on main, which depends
    // on shadow. The order must come out shadow, main, post regardless.
    REQUIRE(graph.add_pass("post").ok());
    REQUIRE(graph.add_pass("main").ok());
    REQUIRE(graph.add_pass("shadow").ok());
    REQUIRE(graph.add_dependency("post", "main").ok());
    REQUIRE(graph.add_dependency("main", "shadow").ok());

    CHECK(run_order(graph) == std::vector<std::string>{"shadow", "main", "post"});
}

TEST_CASE("a pass with no constraints keeps its declared position") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("a").ok());
    REQUIRE(graph.add_pass("b").ok());
    REQUIRE(graph.add_pass("c").ok());
    // c must follow a, but b is unconstrained. b keeps its slot, so the order is
    // a, b, c rather than a, c, b.
    REQUIRE(graph.add_dependency("c", "a").ok());

    CHECK(run_order(graph) == std::vector<std::string>{"a", "b", "c"});
}

TEST_CASE("the order is stable across identical graphs") {
    RenderGraph first;
    RenderGraph second;
    for (RenderGraph* graph : {&first, &second}) {
        REQUIRE(graph->add_pass("world").ok());
        REQUIRE(graph->add_pass("ui").ok());
        REQUIRE(graph->add_pass("overlay").ok());
        REQUIRE(graph->add_dependency("overlay", "ui").ok());
        REQUIRE(graph->add_dependency("ui", "world").ok());
    }

    CHECK(run_order(first) == run_order(second));
}

TEST_CASE("a cycle is refused and names the passes involved") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("a").ok());
    REQUIRE(graph.add_pass("b").ok());
    REQUIRE(graph.add_pass("c").ok());
    REQUIRE(graph.add_dependency("a", "b").ok());
    REQUIRE(graph.add_dependency("b", "a").ok());
    // c is independent; only a and b are stuck. The message names them after
    // "among:", so look there -- the surrounding prose ("cycle", "graph")
    // contains letters that would otherwise match by accident.
    const auto ordered = graph.order();
    REQUIRE_FALSE(ordered.ok());
    const std::string message = ordered.error().message();
    const usize marker = message.find("among:");
    REQUIRE(marker != std::string::npos);
    const std::string stuck = message.substr(marker);
    CHECK(stuck.find('a') != std::string::npos);
    CHECK(stuck.find('b') != std::string::npos);
    CHECK(stuck.find('c') == std::string::npos);
}

TEST_CASE("adding a pass validates its name") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("main").ok());
    // A duplicate name is ambiguous and refused.
    CHECK_FALSE(graph.add_pass("main").ok());
    // An empty name is refused.
    CHECK_FALSE(graph.add_pass("").ok());
    CHECK(graph.pass_count() == 1);
}

TEST_CASE("a dependency requires both passes to exist") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("main").ok());
    CHECK_FALSE(graph.add_dependency("main", "missing").ok());
    CHECK_FALSE(graph.add_dependency("missing", "main").ok());
    CHECK_FALSE(graph.add_dependency("main", "main").ok());
}

TEST_CASE("run stops at the first failing pass and propagates its error") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("first").ok());
    REQUIRE(graph.add_pass("second").ok());
    REQUIRE(graph.add_pass("third").ok());
    REQUIRE(graph.add_dependency("second", "first").ok());
    REQUIRE(graph.add_dependency("third", "second").ok());

    std::vector<std::string> visited;
    const Error error = graph.run([&](std::string_view name) {
        visited.emplace_back(name);
        if (name == "second") {
            return Error{"boom"};
        }
        return Error::none();
    });
    REQUIRE(error);
    CHECK(error.message() == "boom");
    // The third pass never ran.
    CHECK(visited == std::vector<std::string>{"first", "second"});
}

TEST_CASE("each pass runs inside a profiler scope named pass/<name>") {
    // The graph brackets every pass so a FrameReport attributes time per pass.
    // This drives a real profiler frame and reads the names back.
    Profiler profiler;
    Profiler* previous = Profiler::current();
    Profiler::set_current(&profiler);
    REQUIRE(profiler.begin_frame().ok());

    RenderGraph graph;
    REQUIRE(graph.add_pass("shadow").ok());
    REQUIRE(graph.add_pass("main").ok());
    REQUIRE(graph.add_dependency("main", "shadow").ok());
    CHECK_FALSE(graph.run([](std::string_view) { return Error::none(); }));

    REQUIRE(profiler.end_frame().ok());
    Profiler::set_current(previous);

    const auto report = profiler.frame_report();
    REQUIRE(report.ok());
    bool saw_shadow = false;
    bool saw_main = false;
    for (u32 i = 0; i < report.value().scope_count; ++i) {
        const std::string& name = report.value().scopes[i].name;
        saw_shadow = saw_shadow || name == "pass/shadow";
        saw_main = saw_main || name == "pass/main";
    }
    CHECK(saw_shadow);
    CHECK(saw_main);
}

// ---------------------------------------------------------------------------
// Per-pass timings (ADR-0129)
// ---------------------------------------------------------------------------

TEST_CASE("run reads each pass's time back from the profiler frame") {
    // A real profiler frame: each pass does measurable work, and the graph reads
    // the `pass/<name>` scope duration back, keyed by pass name.
    Profiler profiler;
    Profiler* previous = Profiler::current();
    Profiler::set_current(&profiler);
    REQUIRE(profiler.begin_frame().ok());

    RenderGraph graph;
    REQUIRE(graph.add_pass("shadow").ok());
    REQUIRE(graph.add_pass("main").ok());
    REQUIRE(graph.add_dependency("main", "shadow").ok());

    CHECK_FALSE(graph.run([](std::string_view pass) {
        volatile double sink = 0.0;
        for (int i = 0; i < 2000; ++i) {
            sink += static_cast<double>(i) * (pass.empty() ? 1.0 : 0.5);
        }
        static_cast<void>(sink);
        return Error::none();
    }));

    REQUIRE(profiler.end_frame().ok());
    Profiler::set_current(previous);

    const std::vector<RenderGraph::PassTiming>& timings = graph.last_pass_timings();
    REQUIRE(timings.size() == 2);
    CHECK(timings[0].name == "shadow");
    CHECK(timings[1].name == "main");
    // The work above takes a real (if tiny) amount of time, so both are recorded
    // and neither is negative.
    CHECK(timings[0].duration_ms >= 0.0);
    CHECK(timings[1].duration_ms >= 0.0);
    CHECK((timings[0].duration_ms > 0.0 || timings[1].duration_ms > 0.0));
}

TEST_CASE("timings follow the run order, not the declaration order") {
    Profiler profiler;
    Profiler* previous = Profiler::current();
    Profiler::set_current(&profiler);
    REQUIRE(profiler.begin_frame().ok());

    RenderGraph graph;
    REQUIRE(graph.add_pass("present").ok());
    REQUIRE(graph.add_pass("render").ok());
    REQUIRE(graph.add_write("render", "color").ok());
    REQUIRE(graph.add_read("present", "color").ok());

    CHECK_FALSE(graph.run([](std::string_view) { return Error::none(); }));

    REQUIRE(profiler.end_frame().ok());
    Profiler::set_current(previous);

    const std::vector<RenderGraph::PassTiming>& timings = graph.last_pass_timings();
    REQUIRE(timings.size() == 2);
    CHECK(timings[0].name == "render");
    CHECK(timings[1].name == "present");
}

TEST_CASE("timings are empty when the run is outside a profiler frame") {
    Profiler* previous = Profiler::current();
    Profiler::set_current(nullptr);

    RenderGraph graph;
    REQUIRE(graph.add_pass("world").ok());
    CHECK_FALSE(graph.run([](std::string_view) { return Error::none(); }));

    Profiler::set_current(previous);
    // Nothing was recorded, so there is nothing to read back.
    CHECK(graph.last_pass_timings().empty());
}

TEST_CASE("clear drops the recorded timings too") {
    Profiler profiler;
    Profiler* previous = Profiler::current();
    Profiler::set_current(&profiler);
    REQUIRE(profiler.begin_frame().ok());

    RenderGraph graph;
    REQUIRE(graph.add_pass("world").ok());
    CHECK_FALSE(graph.run([](std::string_view) { return Error::none(); }));
    REQUIRE(profiler.end_frame().ok());
    Profiler::set_current(previous);

    REQUIRE_FALSE(graph.last_pass_timings().empty());
    graph.clear();
    CHECK(graph.last_pass_timings().empty());
}

// ---------------------------------------------------------------------------
// Pass culling (ADR-0110)
// ---------------------------------------------------------------------------

TEST_CASE("a pass whose written resource nobody reads is culled") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("gbuffer").ok()); // writes "albedo", nobody reads it
    REQUIRE(graph.add_pass("present").ok()); // writes nothing -> an external effect
    REQUIRE(graph.add_write("gbuffer", "albedo").ok());

    CHECK(graph.culled() == std::vector<std::string>{"gbuffer"});
    CHECK(run_order(graph) == std::vector<std::string>{"present"});
}

TEST_CASE("a pass whose output is read by a live pass is kept") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("shadow").ok());
    REQUIRE(graph.add_pass("main").ok());
    REQUIRE(graph.add_write("shadow", "shadow_map").ok());
    REQUIRE(graph.add_read("main", "shadow_map").ok());
    // `main` writes nothing, so it presents and is live; `shadow` feeds it.
    CHECK(graph.culled().empty());
    CHECK(run_order(graph) == std::vector<std::string>{"shadow", "main"});
}

TEST_CASE("a pass that writes a marked output is never culled") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("post").ok());
    REQUIRE(graph.add_write("post", "swapchain").ok());
    REQUIRE(graph.mark_output("swapchain").ok());

    CHECK(graph.culled().empty());
    CHECK(run_order(graph) == std::vector<std::string>{"post"});
}

TEST_CASE("culling is iterative: a dead chain is dropped end to end") {
    // a -> b -> c, where c reads nothing live and writes nothing live either.
    // a and b write resources only the dead c reads, so both fall with it.
    RenderGraph graph;
    REQUIRE(graph.add_pass("a").ok());
    REQUIRE(graph.add_pass("b").ok());
    REQUIRE(graph.add_pass("c").ok());
    REQUIRE(graph.add_write("a", "x").ok());
    REQUIRE(graph.add_read("b", "x").ok());
    REQUIRE(graph.add_write("b", "y").ok());
    REQUIRE(graph.add_read("c", "y").ok());
    REQUIRE(graph.add_write("c", "z").ok()); // "z" read by nobody, not an output

    CHECK(graph.culled() == std::vector<std::string>{"a", "b", "c"});
    CHECK(run_order(graph).empty());
}

TEST_CASE("a pass with no resource declarations is never culled") {
    // The regression guarantee: a graph built the old way -- names and
    // dependencies only -- runs exactly as before.
    RenderGraph graph;
    REQUIRE(graph.add_pass("world").ok());
    REQUIRE(graph.add_pass("ui").ok());
    REQUIRE(graph.add_dependency("ui", "world").ok());

    CHECK(graph.culled().empty());
    CHECK(run_order(graph) == std::vector<std::string>{"world", "ui"});
}

TEST_CASE("a disabled pass is omitted from the run order and leaves the rest alone") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("shadow").ok());
    REQUIRE(graph.add_pass("main").ok());
    REQUIRE(graph.add_pass("post").ok());
    REQUIRE(graph.add_dependency("post", "main").ok());
    REQUIRE(graph.add_dependency("main", "shadow").ok());
    CHECK(run_order(graph) == std::vector<std::string>{"shadow", "main", "post"});

    REQUIRE(graph.set_pass_disabled("main", true).ok());
    const auto disabled = graph.pass_disabled("main");
    REQUIRE(disabled.ok());
    CHECK(disabled.value());
    // `main` is gone; `post`'s dependency on it is dropped rather than an error,
    // and the two survivors keep their declared order.
    CHECK(graph.culled() == std::vector<std::string>{"main"});
    CHECK(run_order(graph) == std::vector<std::string>{"shadow", "post"});

    // Re-enabling restores the frame exactly: the declaration was never removed.
    REQUIRE(graph.set_pass_disabled("main", false).ok());
    const auto enabled = graph.pass_disabled("main");
    REQUIRE(enabled.ok());
    CHECK_FALSE(enabled.value());
    CHECK(graph.culled().empty());
    CHECK(run_order(graph) == std::vector<std::string>{"shadow", "main", "post"});
}

TEST_CASE("disabling a producer re-derives the resource edge to the next writer") {
    RenderGraph graph;
    // The consumer is declared first, so only the derived edges order it after a
    // writer; it runs as early as those allow, right after the producer. Two
    // passes write the same resource, so the first declared is the producer.
    REQUIRE(graph.add_pass("present").ok());
    REQUIRE(graph.add_pass("first").ok());
    REQUIRE(graph.add_pass("second").ok());
    REQUIRE(graph.add_read("present", "hdr").ok());
    REQUIRE(graph.add_write("first", "hdr").ok());
    REQUIRE(graph.add_write("second", "hdr").ok());
    CHECK(run_order(graph) == std::vector<std::string>{"first", "present", "second"});

    // `first` produces nothing now, so `second` becomes the producer and the
    // consumer is still ordered after it.
    REQUIRE(graph.set_pass_disabled("first", true).ok());
    CHECK(run_order(graph) == std::vector<std::string>{"second", "present"});
}

TEST_CASE("disabling a middle pass re-derives what its producer and consumer become") {
    RenderGraph graph;
    // a -> b -> c by resource access alone: b is the only reader of a's output
    // and the only producer of what c reads.
    REQUIRE(graph.add_pass("a").ok());
    REQUIRE(graph.add_pass("b").ok());
    REQUIRE(graph.add_pass("c").ok());
    REQUIRE(graph.add_write("a", "x").ok());
    REQUIRE(graph.add_read("b", "x").ok());
    REQUIRE(graph.add_write("b", "y").ok());
    REQUIRE(graph.add_read("c", "y").ok());
    CHECK(graph.culled().empty());
    CHECK(run_order(graph) == std::vector<std::string>{"a", "b", "c"});

    // Nobody reads "x" any more, so `a` is culled; `c` declares no writes, so it
    // still presents and runs.
    REQUIRE(graph.set_pass_disabled("b", true).ok());
    CHECK(graph.culled() == std::vector<std::string>{"a", "b"});
    CHECK(run_order(graph) == std::vector<std::string>{"c"});
}

TEST_CASE("disabling validates the pass name and is idempotent") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("main").ok());
    CHECK_FALSE(graph.set_pass_disabled("missing", true).ok());
    CHECK_FALSE(graph.pass_disabled("missing").ok());

    for (int i = 0; i < 2; ++i) {
        REQUIRE(graph.set_pass_disabled("main", true).ok());
    }
    CHECK(run_order(graph).empty());
    REQUIRE(graph.set_pass_disabled("main", false).ok());
    CHECK(run_order(graph) == std::vector<std::string>{"main"});
}

TEST_CASE("a dependency on a culled pass is dropped, not an error") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("shadow").ok());
    REQUIRE(graph.add_pass("main").ok());
    REQUIRE(graph.add_write("shadow", "shadow_map").ok()); // read by nobody
    REQUIRE(graph.add_dependency("main", "shadow").ok());

    CHECK(graph.culled() == std::vector<std::string>{"shadow"});
    // `main` survives; the dangling dependency is simply gone.
    CHECK(run_order(graph) == std::vector<std::string>{"main"});
}

TEST_CASE("a cycle among live passes is still refused") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("a").ok());
    REQUIRE(graph.add_pass("b").ok());
    REQUIRE(graph.add_write("a", "x").ok());
    REQUIRE(graph.add_write("b", "y").ok());
    REQUIRE(graph.add_read("a", "y").ok());
    REQUIRE(graph.add_read("b", "x").ok());
    REQUIRE(graph.add_dependency("a", "b").ok());
    REQUIRE(graph.add_dependency("b", "a").ok());

    const auto ordered = graph.order();
    REQUIRE_FALSE(ordered.ok());
    CHECK(ordered.error().message().find("cycle") != std::string::npos);
}

TEST_CASE("adding a read or write validates the pass and the resource name") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("main").ok());
    CHECK_FALSE(graph.add_read("missing", "x").ok());
    CHECK_FALSE(graph.add_write("missing", "x").ok());
    CHECK_FALSE(graph.add_read("main", "").ok());
    CHECK_FALSE(graph.add_write("main", "").ok());
    CHECK_FALSE(graph.mark_output("").ok());
}

TEST_CASE("declaring the same read or write twice is idempotent") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("shadow").ok());
    REQUIRE(graph.add_pass("main").ok());
    REQUIRE(graph.add_write("shadow", "shadow_map").ok());
    REQUIRE(graph.add_write("shadow", "shadow_map").ok());
    REQUIRE(graph.add_read("main", "shadow_map").ok());
    REQUIRE(graph.add_read("main", "shadow_map").ok());

    CHECK(graph.culled().empty());
    CHECK(run_order(graph) == std::vector<std::string>{"shadow", "main"});
}

TEST_CASE("clear drops resources and outputs as well as passes") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("post").ok());
    REQUIRE(graph.add_write("post", "swapchain").ok());
    REQUIRE(graph.mark_output("swapchain").ok());
    graph.clear();

    CHECK(graph.empty());
    CHECK(graph.culled().empty());
    // A fresh pass writing the same name is culled: the output mark is gone.
    REQUIRE(graph.add_pass("post").ok());
    REQUIRE(graph.add_write("post", "swapchain").ok());
    CHECK(graph.culled() == std::vector<std::string>{"post"});
}

// ---------------------------------------------------------------------------
// Resource-derived ordering (ADR-0128)
// ---------------------------------------------------------------------------

TEST_CASE("a write-then-read orders the producer first without a declared dependency") {
    // Declared consumer-first, and no `add_dependency`: the graph must derive the
    // edge from the fact that `present` reads what `render` writes.
    RenderGraph graph;
    REQUIRE(graph.add_pass("present").ok());
    REQUIRE(graph.add_pass("render").ok());
    REQUIRE(graph.add_write("render", "color").ok());
    REQUIRE(graph.add_read("present", "color").ok());

    CHECK(graph.culled().empty());
    CHECK(run_order(graph) == std::vector<std::string>{"render", "present"});
}

TEST_CASE("an unrelated pass keeps its declared order beside a derived pair") {
    // `hud` shares no resource with the render pair, so it keeps its declared
    // position -- first -- even though the pair is reordered after it.
    RenderGraph graph;
    REQUIRE(graph.add_pass("hud").ok());
    REQUIRE(graph.add_pass("render").ok());
    REQUIRE(graph.add_pass("present").ok());
    REQUIRE(graph.add_write("hud", "hud_out").ok());
    REQUIRE(graph.mark_output("hud_out").ok());
    REQUIRE(graph.add_write("render", "color").ok());
    REQUIRE(graph.add_read("present", "color").ok());

    CHECK(run_order(graph) == std::vector<std::string>{"hud", "render", "present"});
}

TEST_CASE("two writers of one resource are ordered by declaration") {
    // `early` is declared after `late`, so `late` is the producer: the first
    // declared writer wins, and the reader follows both.
    RenderGraph graph;
    REQUIRE(graph.add_pass("late").ok());
    REQUIRE(graph.add_pass("early").ok());
    REQUIRE(graph.add_pass("present").ok());
    REQUIRE(graph.add_write("late", "x").ok());
    REQUIRE(graph.add_write("early", "x").ok());
    REQUIRE(graph.add_read("present", "x").ok());

    CHECK(run_order(graph) == std::vector<std::string>{"late", "early", "present"});
}

TEST_CASE("a derived edge never reverses a declared dependency") {
    // `b` writes what `a` reads, so the access implies b first. The caller
    // declared the opposite (`b` after `a`). The declared order wins rather than
    // a cycle being reported: the caller's statement about the frame is kept.
    RenderGraph graph;
    REQUIRE(graph.add_pass("a").ok());
    REQUIRE(graph.add_pass("b").ok());
    REQUIRE(graph.add_write("b", "x").ok());
    REQUIRE(graph.add_read("a", "x").ok());
    REQUIRE(graph.add_dependency("b", "a").ok());

    CHECK(run_order(graph) == std::vector<std::string>{"a", "b"});
}

TEST_CASE("a pass that reads and writes one resource is not ordered against itself") {
    // A read-modify-write pass is both the producer and its own consumer; no
    // self-edge is derived, so the graph stays acyclic and the pass runs once.
    RenderGraph graph;
    REQUIRE(graph.add_pass("accumulate").ok());
    REQUIRE(graph.add_pass("present").ok());
    REQUIRE(graph.add_read("accumulate", "buffer").ok());
    REQUIRE(graph.add_write("accumulate", "buffer").ok());
    REQUIRE(graph.add_read("present", "buffer").ok());

    CHECK(graph.culled().empty());
    CHECK(run_order(graph) == std::vector<std::string>{"accumulate", "present"});
}

TEST_CASE("a cycle made only of resource edges is reported, not resolved") {
    // Each pass writes what the other reads: there is no order that runs both, so
    // the graph reports the cycle rather than inventing one.
    RenderGraph graph;
    REQUIRE(graph.add_pass("a").ok());
    REQUIRE(graph.add_pass("b").ok());
    REQUIRE(graph.add_write("a", "x").ok());
    REQUIRE(graph.add_write("b", "y").ok());
    REQUIRE(graph.add_read("a", "y").ok());
    REQUIRE(graph.add_read("b", "x").ok());

    const auto result = graph.order();
    REQUIRE_FALSE(result.ok());
    CHECK(result.error().message().find("cycle") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Render-target ownership and aliasing (ADR-0100)
// ---------------------------------------------------------------------------

namespace {

rhi::RenderTargetDesc color_target(std::string name, u32 width = 320, u32 height = 240) {
    rhi::RenderTargetDesc desc;
    desc.name = std::move(name);
    desc.width = width;
    desc.height = height;
    desc.color = true;
    return desc;
}

} // namespace

TEST_CASE("a target description is validated when it is declared") {
    RenderGraph graph;
    CHECK_FALSE(graph.add_target(color_target("")).ok());          // empty name
    CHECK_FALSE(graph.add_target(color_target("x", 0, 240)).ok()); // zero width
    CHECK_FALSE(graph.add_target(color_target("x", 320, 0)).ok()); // zero height
    rhi::RenderTargetDesc bare;
    bare.name = "bare"; // no attachment at all
    CHECK_FALSE(graph.add_target(bare).ok());
    CHECK(graph.add_target(color_target("main")).ok());
    // A duplicate name is ambiguous and refused.
    CHECK_FALSE(graph.add_target(color_target("main")).ok());
    CHECK(graph.target_count() == 1);
}

TEST_CASE("two targets whose lifetimes do not overlap are aliased") {
    // `shadow` is written by `a` and read by `b`; `post` is written by `c` and
    // read by `d`. a -> b -> c -> d, so shadow's last use (b) precedes post's
    // first use (c) and the two share one slot. Both are the same shape, as
    // aliasing requires.
    RenderGraph graph;
    REQUIRE(graph.add_pass("a").ok());
    REQUIRE(graph.add_pass("b").ok());
    REQUIRE(graph.add_pass("c").ok());
    REQUIRE(graph.add_pass("d").ok());
    REQUIRE(graph.add_dependency("b", "a").ok());
    REQUIRE(graph.add_dependency("c", "b").ok());
    REQUIRE(graph.add_dependency("d", "c").ok());
    REQUIRE(graph.add_write("a", "shadow").ok());
    REQUIRE(graph.add_read("b", "shadow").ok());
    REQUIRE(graph.add_write("c", "post").ok());
    REQUIRE(graph.add_read("d", "post").ok()); // keeps "post" live
    REQUIRE(graph.add_target(color_target("shadow")).ok());
    REQUIRE(graph.add_target(color_target("post")).ok());

    const auto planned = graph.plan();
    REQUIRE(planned.ok());
    REQUIRE(planned.value().slots.size() == 2);
    CHECK(planned.value().slots[0] == planned.value().slots[1]);
    CHECK(planned.value().slot_count == 1);
}

TEST_CASE("two targets whose lifetimes overlap are not aliased") {
    // Both are live on the same pass, so they cannot share an allocation.
    RenderGraph graph;
    REQUIRE(graph.add_pass("main").ok());
    REQUIRE(graph.add_pass("present").ok());
    REQUIRE(graph.add_dependency("present", "main").ok());
    REQUIRE(graph.add_write("main", "color").ok());
    REQUIRE(graph.add_write("main", "depth").ok());
    REQUIRE(graph.add_read("present", "color").ok());
    REQUIRE(graph.add_read("present", "depth").ok());
    REQUIRE(graph.add_target(color_target("color")).ok());
    REQUIRE(graph.add_target(color_target("depth")).ok());

    const auto planned = graph.plan();
    REQUIRE(planned.ok());
    REQUIRE(planned.value().slots.size() == 2);
    CHECK(planned.value().slots[0] != planned.value().slots[1]);
    CHECK(planned.value().slot_count == 2);
}

TEST_CASE("aliasing requires identical shapes") {
    // Same disjoint lifetimes, different sizes: no aliasing.
    RenderGraph graph;
    REQUIRE(graph.add_pass("a").ok());
    REQUIRE(graph.add_pass("b").ok());
    REQUIRE(graph.add_pass("c").ok());
    REQUIRE(graph.add_dependency("b", "a").ok());
    REQUIRE(graph.add_dependency("c", "b").ok());
    REQUIRE(graph.add_write("a", "small").ok());
    REQUIRE(graph.add_read("b", "small").ok());
    REQUIRE(graph.add_write("c", "large").ok());
    REQUIRE(graph.add_read("b", "large").ok());
    REQUIRE(graph.add_target(color_target("small", 320, 240)).ok());
    REQUIRE(graph.add_target(color_target("large", 1920, 1080)).ok());

    const auto planned = graph.plan();
    REQUIRE(planned.ok());
    CHECK(planned.value().slots[0] != planned.value().slots[1]);
    CHECK(planned.value().slot_count == 2);
}

TEST_CASE("the graph reports which targets share a slot") {
    // Two disjoint targets of the same shape alias one slot, so they are reported
    // as one group of two: this is the pair ADR-0100 claims is safe to share, made
    // observable rather than inferred from the slot numbers.
    RenderGraph graph;
    REQUIRE(graph.add_pass("a").ok());
    REQUIRE(graph.add_pass("b").ok());
    REQUIRE(graph.add_pass("c").ok());
    REQUIRE(graph.add_pass("d").ok());
    REQUIRE(graph.add_dependency("b", "a").ok());
    REQUIRE(graph.add_dependency("c", "b").ok());
    REQUIRE(graph.add_dependency("d", "c").ok());
    REQUIRE(graph.add_write("a", "shadow").ok());
    REQUIRE(graph.add_read("b", "shadow").ok());
    REQUIRE(graph.add_write("c", "post").ok());
    REQUIRE(graph.add_read("d", "post").ok());
    REQUIRE(graph.add_target(color_target("shadow")).ok());
    REQUIRE(graph.add_target(color_target("post")).ok());

    const auto groups = graph.slot_groups();
    REQUIRE(groups.ok());
    REQUIRE(groups.value().size() == 1);
    REQUIRE(groups.value()[0].targets.size() == 2);
    CHECK(groups.value()[0].targets[0] == "shadow");
    CHECK(groups.value()[0].targets[1] == "post");
}

TEST_CASE("targets whose lifetimes overlap are reported in separate groups") {
    // A mis-declared lifetime is what this report exists to catch: two targets live
    // on the same pass must never appear in one group, and here they do not.
    RenderGraph graph;
    REQUIRE(graph.add_pass("main").ok());
    REQUIRE(graph.add_pass("present").ok());
    REQUIRE(graph.add_dependency("present", "main").ok());
    REQUIRE(graph.add_write("main", "color").ok());
    REQUIRE(graph.add_write("main", "depth").ok());
    REQUIRE(graph.add_read("present", "color").ok());
    REQUIRE(graph.add_read("present", "depth").ok());
    REQUIRE(graph.add_target(color_target("color")).ok());
    REQUIRE(graph.add_target(color_target("depth")).ok());

    const auto groups = graph.slot_groups();
    REQUIRE(groups.ok());
    REQUIRE(groups.value().size() == 2);
    CHECK(groups.value()[0].targets.size() == 1);
    CHECK(groups.value()[1].targets.size() == 1);
    CHECK(groups.value()[0].targets[0] != groups.value()[1].targets[0]);
}

TEST_CASE("a resize re-describes a target and the report follows the alias plan") {
    // Aliasing is keyed on identical descriptions, so resizing one of a sharing pair
    // separates them, and resizing it back re-aliases them.
    RenderGraph graph;
    REQUIRE(graph.add_pass("a").ok());
    REQUIRE(graph.add_pass("b").ok());
    REQUIRE(graph.add_pass("c").ok());
    REQUIRE(graph.add_pass("d").ok());
    REQUIRE(graph.add_dependency("b", "a").ok());
    REQUIRE(graph.add_dependency("c", "b").ok());
    REQUIRE(graph.add_dependency("d", "c").ok());
    REQUIRE(graph.add_write("a", "shadow").ok());
    REQUIRE(graph.add_read("b", "shadow").ok());
    REQUIRE(graph.add_write("c", "post").ok());
    REQUIRE(graph.add_read("d", "post").ok());
    REQUIRE(graph.add_target(color_target("shadow")).ok());
    REQUIRE(graph.add_target(color_target("post")).ok());

    const auto before = graph.slot_groups();
    REQUIRE(before.ok());
    REQUIRE(before.value().size() == 1);
    CHECK(before.value()[0].targets.size() == 2);

    // A resize that changes the shape: no longer the same allocation, so the pair
    // separates into two groups.
    REQUIRE(graph.set_target_desc(color_target("post", 640, 480)).ok());
    const auto separated = graph.slot_groups();
    REQUIRE(separated.ok());
    REQUIRE(separated.value().size() == 2);
    CHECK(separated.value()[0].targets.size() == 1);
    CHECK(separated.value()[1].targets.size() == 1);

    // Back to the shared shape: they alias again.
    REQUIRE(graph.set_target_desc(color_target("post")).ok());
    const auto aliased_again = graph.slot_groups();
    REQUIRE(aliased_again.ok());
    REQUIRE(aliased_again.value().size() == 1);
    CHECK(aliased_again.value()[0].targets.size() == 2);
}

TEST_CASE("a target no live pass touches is dead and gets no slot") {
    RenderGraph graph;
    REQUIRE(graph.add_pass("present").ok()); // writes nothing
    REQUIRE(graph.add_target(color_target("unused")).ok());

    const auto planned = graph.plan();
    REQUIRE(planned.ok());
    REQUIRE(planned.value().slots.size() == 1);
    CHECK(planned.value().slots[0] == RenderGraph::TargetPlan::kNoSlot);
    CHECK(planned.value().slot_count == 0);
}

TEST_CASE("allocate creates one target per slot and aliased targets share it") {
    Result<std::unique_ptr<rhi::Device>> device = rhi::create_null_device();
    REQUIRE(device.ok());

    RenderGraph graph;
    REQUIRE(graph.add_pass("a").ok());
    REQUIRE(graph.add_pass("b").ok());
    REQUIRE(graph.add_pass("c").ok());
    REQUIRE(graph.add_pass("d").ok());
    REQUIRE(graph.add_dependency("b", "a").ok());
    REQUIRE(graph.add_dependency("c", "b").ok());
    REQUIRE(graph.add_dependency("d", "c").ok());
    REQUIRE(graph.add_write("a", "shadow").ok());
    REQUIRE(graph.add_read("b", "shadow").ok());
    REQUIRE(graph.add_write("c", "post").ok());
    REQUIRE(graph.add_read("d", "post").ok());
    REQUIRE(graph.add_target(color_target("shadow")).ok());
    REQUIRE(graph.add_target(color_target("post")).ok());

    CHECK(graph.allocate(*device.value()).ok());
    // The alias is observable: both names resolve to the *same* allocation.
    rhi::RenderTarget* shadow = graph.target("shadow");
    rhi::RenderTarget* post = graph.target("post");
    REQUIRE(shadow != nullptr);
    REQUIRE(post != nullptr);
    CHECK(shadow == post);
    CHECK(shadow->width() == 320);
    CHECK(shadow->height() == 240);
    CHECK(graph.target("absent") == nullptr);

    // Releasing drops the allocations but keeps the declarations.
    graph.release();
    CHECK(graph.target("shadow") == nullptr);
    CHECK(graph.target_count() == 2);
}

TEST_CASE("allocate refuses a graph whose dependencies form a cycle") {
    Result<std::unique_ptr<rhi::Device>> device = rhi::create_null_device();
    REQUIRE(device.ok());

    RenderGraph graph;
    REQUIRE(graph.add_pass("a").ok());
    REQUIRE(graph.add_pass("b").ok());
    REQUIRE(graph.add_write("a", "x").ok());
    REQUIRE(graph.add_write("b", "y").ok());
    REQUIRE(graph.add_read("a", "y").ok());
    REQUIRE(graph.add_read("b", "x").ok());
    REQUIRE(graph.add_dependency("a", "b").ok());
    REQUIRE(graph.add_dependency("b", "a").ok());
    REQUIRE(graph.add_target(color_target("x")).ok());
    REQUIRE(graph.add_target(color_target("y")).ok());

    CHECK_FALSE(graph.plan().ok());
    const Error error = graph.allocate(*device.value());
    REQUIRE(error);
    CHECK(error.message().find("cycle") != std::string::npos);
}

TEST_CASE("clear drops target declarations") {
    RenderGraph graph;
    REQUIRE(graph.add_target(color_target("main")).ok());
    graph.clear();
    CHECK(graph.target_count() == 0);
}

// ---------------------------------------------------------------------------
// Render-target resize (ADR-0100)
// ---------------------------------------------------------------------------

TEST_CASE("set_target_desc validates the new description and requires a known name") {
    RenderGraph graph;
    REQUIRE(graph.add_target(color_target("main")).ok());
    // The name identifies the target, so it must match a declared one.
    CHECK_FALSE(graph.set_target_desc(color_target("absent")).ok());
    // The new description is validated exactly as `add_target`'s is.
    CHECK_FALSE(graph.set_target_desc(color_target("main", 0, 240)).ok()); // zero width
    CHECK_FALSE(graph.set_target_desc(color_target("main", 320, 0)).ok()); // zero height
    rhi::RenderTargetDesc bare;
    bare.name = "main"; // no attachment at all
    CHECK_FALSE(graph.set_target_desc(bare).ok());
    // A valid resize is accepted and leaves the count unchanged.
    CHECK(graph.set_target_desc(color_target("main", 1280, 720)).ok());
    CHECK(graph.target_count() == 1);
}

TEST_CASE("re-declaring a target and re-allocating rebuilds it at the new size") {
    Result<std::unique_ptr<rhi::Device>> device = rhi::create_null_device();
    REQUIRE(device.ok());

    RenderGraph graph;
    REQUIRE(graph.add_pass("main").ok());
    REQUIRE(graph.add_pass("present").ok());
    REQUIRE(graph.add_dependency("present", "main").ok());
    REQUIRE(graph.add_write("main", "color").ok());
    REQUIRE(graph.add_read("present", "color").ok());
    REQUIRE(graph.add_target(color_target("color", 320, 240)).ok());

    REQUIRE(graph.allocate(*device.value()).ok());
    REQUIRE(graph.target("color") != nullptr);
    CHECK(graph.target("color")->width() == 320);
    CHECK(graph.target("color")->height() == 240);

    // A window or panel resize re-describes the target; the allocation is stale
    // until the next `allocate()`, which rebuilds it at the new size.
    REQUIRE(graph.set_target_desc(color_target("color", 1920, 1080)).ok());
    REQUIRE(graph.allocate(*device.value()).ok());
    REQUIRE(graph.target("color") != nullptr);
    CHECK(graph.target("color")->width() == 1920);
    CHECK(graph.target("color")->height() == 1080);
}

TEST_CASE("a second allocate at the same size reuses nothing stale") {
    Result<std::unique_ptr<rhi::Device>> device = rhi::create_null_device();
    REQUIRE(device.ok());

    RenderGraph graph;
    REQUIRE(graph.add_pass("main").ok());
    REQUIRE(graph.add_pass("present").ok());
    REQUIRE(graph.add_dependency("present", "main").ok());
    REQUIRE(graph.add_write("main", "color").ok());
    REQUIRE(graph.add_read("present", "color").ok());
    REQUIRE(graph.add_target(color_target("color", 320, 240)).ok());
    REQUIRE(graph.allocate(*device.value()).ok());

    REQUIRE(graph.set_target_desc(color_target("color", 1920, 1080)).ok());
    REQUIRE(graph.allocate(*device.value()).ok());
    // A further allocate with no change must not fall back to the pre-resize
    // allocation: `allocate()` releases first, so each run builds from the plan.
    REQUIRE(graph.allocate(*device.value()).ok());
    REQUIRE(graph.target("color") != nullptr);
    CHECK(graph.target("color")->width() == 1920);
    CHECK(graph.target("color")->height() == 1080);
}

TEST_CASE("a resize re-runs the alias plan against the new shapes") {
    Result<std::unique_ptr<rhi::Device>> device = rhi::create_null_device();
    REQUIRE(device.ok());

    // Two disjoint targets of the same shape alias one slot; resizing one to a
    // different shape must split them, because a slot is allocated once from one
    // description. a -> b -> c -> d: `first` lives a..b, `second` lives c..d.
    RenderGraph graph;
    REQUIRE(graph.add_pass("a").ok());
    REQUIRE(graph.add_pass("b").ok());
    REQUIRE(graph.add_pass("c").ok());
    REQUIRE(graph.add_pass("d").ok());
    REQUIRE(graph.add_dependency("b", "a").ok());
    REQUIRE(graph.add_dependency("c", "b").ok());
    REQUIRE(graph.add_dependency("d", "c").ok());
    REQUIRE(graph.add_write("a", "first").ok());
    REQUIRE(graph.add_read("b", "first").ok());
    REQUIRE(graph.add_write("c", "second").ok());
    REQUIRE(graph.add_read("d", "second").ok());
    REQUIRE(graph.add_target(color_target("first", 320, 240)).ok());
    REQUIRE(graph.add_target(color_target("second", 320, 240)).ok());

    const auto before = graph.plan();
    REQUIRE(before.ok());
    CHECK(before.value().slot_count == 1);

    REQUIRE(graph.set_target_desc(color_target("second", 1920, 1080)).ok());
    const auto after = graph.plan();
    REQUIRE(after.ok());
    CHECK(after.value().slot_count == 2);

    REQUIRE(graph.allocate(*device.value()).ok());
    REQUIRE(graph.target("first") != nullptr);
    REQUIRE(graph.target("second") != nullptr);
    CHECK(graph.target("first")->width() == 320);
    CHECK(graph.target("second")->width() == 1920);
    CHECK((graph.target("first") != graph.target("second")));
}
