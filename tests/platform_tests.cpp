#include "nova/platform/input.hpp"
#include "nova/platform/window.hpp"

#include <doctest/doctest.h>

using namespace nova;
using namespace nova::platform;

TEST_CASE("input: pressed and released are edge-triggered per frame") {
    Input in;
    in.begin_frame();
    in.on_key(Key::W, true);
    CHECK(in.is_down(Key::W));
    CHECK(in.was_pressed(Key::W));

    in.begin_frame(); // still held
    CHECK(in.is_down(Key::W));
    CHECK_FALSE(in.was_pressed(Key::W));

    in.begin_frame();
    in.on_key(Key::W, false);
    CHECK_FALSE(in.is_down(Key::W));
    CHECK(in.was_released(Key::W));

    in.begin_frame();
    CHECK_FALSE(in.was_released(Key::W));
}

TEST_CASE("input: mouse deltas accumulate within a frame and clear on the next") {
    Input in;
    in.begin_frame();
    in.on_mouse_move(10, 20, 3, -1);
    in.on_mouse_move(12, 21, 2, 1);
    in.on_mouse_wheel(1.0f);
    in.on_mouse_button(MouseButton::Right, true);
    CHECK(in.mouse_x() == 12);
    CHECK(in.mouse_dx() == 5);
    CHECK(in.mouse_dy() == 0);
    CHECK(in.wheel_delta() == 1.0f);
    CHECK(in.was_pressed(MouseButton::Right));

    in.begin_frame();
    CHECK(in.mouse_dx() == 0);
    CHECK(in.wheel_delta() == 0);
    CHECK(in.mouse_x() == 12);
    CHECK(in.is_down(MouseButton::Right));
}

TEST_CASE("input: a press and release inside one frame still report both edges") {
    Input in;
    in.begin_frame();
    in.on_mouse_button(MouseButton::Left, true);
    in.on_mouse_button(MouseButton::Left, false);
    CHECK(in.was_pressed(MouseButton::Left));
    CHECK(in.was_released(MouseButton::Left));
    CHECK_FALSE(in.is_down(MouseButton::Left));

    in.begin_frame();
    CHECK_FALSE(in.was_pressed(MouseButton::Left));
    CHECK_FALSE(in.was_released(MouseButton::Left));

    // Normal multi-frame click is unchanged.
    in.on_mouse_button(MouseButton::Left, true);
    CHECK(in.was_pressed(MouseButton::Left));
    CHECK_FALSE(in.was_released(MouseButton::Left));
    in.begin_frame();
    CHECK_FALSE(in.was_pressed(MouseButton::Left));
    in.on_mouse_button(MouseButton::Left, false);
    CHECK(in.was_released(MouseButton::Left));
}

TEST_CASE("input: reset releases everything and Unknown is ignored") {
    Input in;
    in.on_key(Key::Space, true);
    in.on_mouse_button(MouseButton::Left, true);
    in.on_key(Key::Unknown, true);
    CHECK_FALSE(in.is_down(Key::Unknown));
    in.reset();
    CHECK_FALSE(in.is_down(Key::Space));
    CHECK_FALSE(in.is_down(MouseButton::Left));
}

TEST_CASE("window: headless backend runs until close is requested") {
    WindowDesc desc;
    desc.backend = Backend::Headless;
    desc.width = 320;
    desc.height = 200;
    auto window = create_window(desc);
    REQUIRE(window);
    CHECK(window->backend() == Backend::Headless);
    CHECK(window->size().width == 320);
    CHECK(window->native_handle() == nullptr);

    Input in;
    CHECK(window->poll_events(in));
    window->request_close();
    CHECK(window->should_close());
    CHECK_FALSE(window->poll_events(in));
}

TEST_CASE("window: unavailable backends fail cleanly") {
    if (!backend_available(Backend::SDL3)) {
        WindowDesc desc;
        desc.backend = Backend::SDL3;
        CHECK(create_window(desc) == nullptr);
    }
    CHECK(backend_available(Backend::Headless));
}

TEST_CASE("input: gamepad buttons act as their mapped key / mouse button only while the mapping is on") {
    Input in;
    const PadMapping map = PadMapping::defaults();
    in.on_pad_connected(true, "Test Pad");
    CHECK(in.pad_connected());
    CHECK(in.pad_name() == "Test Pad");

    in.begin_frame();
    in.on_pad_button(PadButton::South, true);
    in.apply_pad_mapping(map, false); // editor: mapping off
    CHECK(in.is_down(PadButton::South));
    CHECK(in.was_pressed(PadButton::South));
    CHECK_FALSE(in.is_down(Key::Space));

    in.apply_pad_mapping(map, true); // Play
    CHECK(in.is_down(Key::Space));
    CHECK(in.was_pressed(Key::Space));

    in.begin_frame();
    in.apply_pad_mapping(map, true);
    CHECK(in.is_down(Key::Space));
    CHECK_FALSE(in.was_pressed(Key::Space)); // held, not a new press

    in.begin_frame();
    in.on_pad_button(PadButton::South, false);
    in.apply_pad_mapping(map, true);
    CHECK_FALSE(in.is_down(Key::Space));
    CHECK(in.was_released(Key::Space));

    // A keyboard key held at the same time stays held when the pad lets go.
    in.begin_frame();
    in.on_key(Key::Space, true);
    in.on_pad_button(PadButton::South, true);
    in.apply_pad_mapping(map, true);
    in.begin_frame();
    in.on_pad_button(PadButton::South, false);
    in.apply_pad_mapping(map, true);
    CHECK(in.is_down(Key::Space));
    CHECK_FALSE(in.was_released(Key::Space));
}

TEST_CASE("input: triggers press past half travel and drive the mapped mouse button") {
    Input in;
    const PadMapping map = PadMapping::defaults();
    in.on_pad_connected(true, "Pad");
    in.begin_frame();
    in.on_pad_axis(PadAxis::RightTrigger, 0.4f);
    in.apply_pad_mapping(map, true);
    CHECK_FALSE(in.is_down(PadButton::RightTrigger));
    CHECK_FALSE(in.is_down(MouseButton::Left));
    in.on_pad_axis(PadAxis::RightTrigger, 0.9f);
    in.apply_pad_mapping(map, true);
    CHECK(in.is_down(PadButton::RightTrigger));
    CHECK(in.is_down(MouseButton::Left));
    CHECK(in.was_pressed(MouseButton::Left));
    in.begin_frame();
    in.on_pad_axis(PadAxis::RightTrigger, 0.45f); // hysteresis: still held
    in.apply_pad_mapping(map, true);
    CHECK(in.is_down(MouseButton::Left));
    in.on_pad_axis(PadAxis::RightTrigger, 0.1f);
    in.apply_pad_mapping(map, true);
    CHECK_FALSE(in.is_down(MouseButton::Left));
    CHECK(in.was_released(MouseButton::Left));
    CHECK(in.pad_axis(PadAxis::RightTrigger) == doctest::Approx(0.1f));
}

TEST_CASE("input: sticks use a radial deadzone and +Y = forward") {
    Input in;
    in.on_pad_connected(true, "Pad");
    f32 x = 1.0f, y = 1.0f;
    in.on_pad_axis(PadAxis::LeftX, 0.1f);
    in.on_pad_axis(PadAxis::LeftY, -0.1f);
    in.pad_stick(false, 0.2f, x, y);
    CHECK(x == 0.0f);
    CHECK(y == 0.0f);
    in.on_pad_axis(PadAxis::LeftX, 0.0f);
    in.on_pad_axis(PadAxis::LeftY, -1.0f); // SDL: up = negative
    in.pad_stick(false, 0.2f, x, y);
    CHECK(x == doctest::Approx(0.0f));
    CHECK(y == doctest::Approx(1.0f));
    in.on_pad_connected(false, {});
    CHECK_FALSE(in.pad_connected());
    in.pad_stick(false, 0.2f, x, y);
    CHECK(y == 0.0f);
}

TEST_CASE("input: key, mouse and pad names round-trip") {
    for (usize i = 1; i < static_cast<usize>(Key::Count); ++i) {
        Key k{};
        REQUIRE(key_from_name(key_name(static_cast<Key>(i)), k));
        CHECK(k == static_cast<Key>(i));
    }
    for (usize i = 0; i < kPadButtonCount; ++i) {
        PadButton b{};
        REQUIRE(pad_button_from_name(pad_button_name(static_cast<PadButton>(i)), b));
        CHECK(b == static_cast<PadButton>(i));
    }
    Key k{};
    CHECK(key_from_name("left shift", k));
    CHECK(k == Key::LeftShift);
    CHECK(key_from_name("num7", k));
    CHECK(k == Key::Num7);
    PadButton b{};
    CHECK(pad_button_from_name("Pad A", b));
    CHECK(b == PadButton::South);
    CHECK(pad_button_from_name("r2", b));
    CHECK(b == PadButton::RightTrigger);
    CHECK_FALSE(pad_button_from_name("Z", b));
    PadBind bind{};
    CHECK(pad_bind_from_name("Mouse Right", bind));
    CHECK(bind.mouse == MouseButton::Right);
    CHECK(pad_bind_from_name("-", bind));
    CHECK(bind.empty());
}

TEST_CASE("input: gamepad mapping saves to text and loads back") {
    PadMapping m = PadMapping::defaults();
    m.buttons[static_cast<usize>(PadButton::South)] = PadBind{Key::F, MouseButton::Count};
    m.buttons[static_cast<usize>(PadButton::LeftTrigger)] = PadBind{};
    m.look_speed = 1.7f;
    m.invert_y = true;
    const std::string text = pad_mapping_to_text(m);

    PadMapping back{};
    pad_mapping_from_text(text, back);
    for (usize i = 0; i < kPadButtonCount; ++i) {
        CHECK(back.buttons[i].key == m.buttons[i].key);
        CHECK(back.buttons[i].mouse == m.buttons[i].mouse);
    }
    CHECK(back.look_speed == doctest::Approx(1.7f));
    CHECK(back.invert_y);

    PadMapping keep = PadMapping::defaults();
    pad_mapping_from_text("# comment\r\nB = Space\r\nnonsense\r\nRT = Not A Key\r\ndeadzone = 5\r\n", keep);
    CHECK(keep.buttons[static_cast<usize>(PadButton::East)].key == Key::Space);
    CHECK(keep.buttons[static_cast<usize>(PadButton::RightTrigger)].mouse == MouseButton::Left); // bad value: kept
    CHECK(keep.deadzone == doctest::Approx(0.9f));
}
