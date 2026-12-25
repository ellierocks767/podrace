// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DolphinNoGUI/Platform.h"

#include <algorithm>
#include <cerrno>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xdg-decoration-unstable-v1-client-protocol.h>
#include <xdg-shell-client-protocol.h>

#include "Common/Wayland/ContentType.h"
#include "Core/Config/MainSettings.h"
#include "Core/Core.h"
#include "Core/Orca/Status.h"
#include "Core/Rollback/LinkReplay.h"
#include "Core/State.h"
#include "Core/System.h"
#include "InputCommon/ControllerInterface/ControllerInterface.h"
#include "InputCommon/Shortcuts.h"
#include "UICommon/UICommon.h"
#include "VideoCommon/Present.h"

namespace
{
class PlatformWayland final : public Platform
{
public:
  ~PlatformWayland() override;
  bool Init() override;
  void SetTitle(const std::string& title) override;
  void MainLoop() override;
  WindowSystemInfo GetWindowSystemInfo() const override;

protected:
  void ToggleFullscreen() override;

private:
  void BindGlobal(wl_registry* registry, uint32_t name, std::string_view interface,
                  uint32_t version);
  void Configure(int width, int height, wl_array* states);
  void UpdateSeat(uint32_t capabilities);
  void UpdateKey(uint32_t key, bool pressed);
  bool DispatchEvents();

  wl_display* m_display = nullptr;
  wl_registry* m_registry = nullptr;
  wl_compositor* m_compositor = nullptr;
  wl_surface* m_surface = nullptr;
  wl_seat* m_seat = nullptr;
  wl_keyboard* m_keyboard = nullptr;
  wl_pointer* m_pointer = nullptr;
  double m_pointer_x = 0;
  double m_pointer_y = 0;
  bool m_left_shift = false;
  bool m_right_shift = false;
  bool m_left_alt = false;
  bool m_right_alt = false;
  xdg_wm_base* m_shell = nullptr;
  xdg_surface* m_shell_surface = nullptr;
  xdg_toplevel* m_toplevel = nullptr;
  zxdg_decoration_manager_v1* m_decoration_manager = nullptr;
  zxdg_toplevel_decoration_v1* m_decoration = nullptr;
  int m_width = 1;
  int m_height = 1;
  int m_windowed_width = 1;
  int m_windowed_height = 1;
  int m_next_width = 0;
  int m_next_height = 0;
  bool m_configured = false;
  bool m_resize_pending = false;
};

PlatformWayland::~PlatformWayland()
{
  Common::Wayland::ShutdownContentType();
  if (m_pointer)
    wl_pointer_release(m_pointer);
  if (m_keyboard)
    wl_keyboard_release(m_keyboard);
  if (m_seat)
    wl_seat_release(m_seat);
  if (m_decoration)
    zxdg_toplevel_decoration_v1_destroy(m_decoration);
  if (m_toplevel)
    xdg_toplevel_destroy(m_toplevel);
  if (m_shell_surface)
    xdg_surface_destroy(m_shell_surface);
  if (m_surface)
    wl_surface_destroy(m_surface);
  if (m_decoration_manager)
    zxdg_decoration_manager_v1_destroy(m_decoration_manager);
  if (m_shell)
    xdg_wm_base_destroy(m_shell);
  if (m_compositor)
    wl_compositor_destroy(m_compositor);
  if (m_registry)
    wl_registry_destroy(m_registry);
  if (m_display)
    wl_display_disconnect(m_display);
}

void PlatformWayland::BindGlobal(wl_registry* registry, uint32_t name, std::string_view interface,
                                 uint32_t version)
{
  if (interface == wl_compositor_interface.name && !m_compositor)
    m_compositor =
        static_cast<wl_compositor*>(wl_registry_bind(registry, name, &wl_compositor_interface, 1));
  else if (interface == xdg_wm_base_interface.name && !m_shell)
    m_shell =
        static_cast<xdg_wm_base*>(wl_registry_bind(registry, name, &xdg_wm_base_interface, 1));
  else if (interface == zxdg_decoration_manager_v1_interface.name && !m_decoration_manager)
    m_decoration_manager = static_cast<zxdg_decoration_manager_v1*>(
        wl_registry_bind(registry, name, &zxdg_decoration_manager_v1_interface, 1));
  else if (interface == wl_seat_interface.name && !m_seat &&
           version >= WL_SEAT_RELEASE_SINCE_VERSION)
  {
    static constexpr wl_seat_listener listener = {
        .capabilities =
            [](void* data, wl_seat*, uint32_t capabilities) {
              static_cast<PlatformWayland*>(data)->UpdateSeat(capabilities);
            },
        .name = [](void*, wl_seat*, const char*) {},
    };
    m_seat = static_cast<wl_seat*>(
        wl_registry_bind(registry, name, &wl_seat_interface, WL_SEAT_RELEASE_SINCE_VERSION));
    wl_seat_add_listener(m_seat, &listener, this);
  }
}

bool PlatformWayland::Init()
{
  m_display = wl_display_connect(nullptr);
  if (!m_display)
    return false;

  static constexpr wl_registry_listener registry_listener = {
      [](void* data, wl_registry* registry, uint32_t name, const char* interface,
         uint32_t version) {
        static_cast<PlatformWayland*>(data)->BindGlobal(registry, name, interface, version);
      },
      [](void*, wl_registry*, uint32_t) {},
  };
  m_registry = wl_display_get_registry(m_display);
  wl_registry_add_listener(m_registry, &registry_listener, this);
  if (wl_display_roundtrip(m_display) < 0 || !m_compositor || !m_shell)
    return false;

  static constexpr xdg_wm_base_listener shell_listener = {
      [](void*, xdg_wm_base* shell, uint32_t serial) { xdg_wm_base_pong(shell, serial); },
  };
  xdg_wm_base_add_listener(m_shell, &shell_listener, this);

  m_surface = wl_compositor_create_surface(m_compositor);
  m_shell_surface = xdg_wm_base_get_xdg_surface(m_shell, m_surface);
  m_toplevel = xdg_surface_get_toplevel(m_shell_surface);
  static constexpr xdg_surface_listener surface_listener = {
      [](void* data, xdg_surface* surface, uint32_t serial) {
        auto& self = *static_cast<PlatformWayland*>(data);
        xdg_surface_ack_configure(surface, serial);
        const int width = self.m_next_width > 0 ? self.m_next_width : self.m_windowed_width;
        const int height = self.m_next_height > 0 ? self.m_next_height : self.m_windowed_height;
        self.m_resize_pending |= width != self.m_width || height != self.m_height;
        self.m_width = width;
        self.m_height = height;
        if (!self.m_window_fullscreen)
        {
          self.m_windowed_width = width;
          self.m_windowed_height = height;
        }
        self.m_configured = true;
      },
  };
  static constexpr xdg_toplevel_listener toplevel_listener = {
      .configure =
          [](void* data, xdg_toplevel*, int32_t width, int32_t height, wl_array* states) {
            static_cast<PlatformWayland*>(data)->Configure(width, height, states);
          },
      .close = [](void* data,
                  xdg_toplevel*) { static_cast<PlatformWayland*>(data)->RequestShutdown(); },
      .configure_bounds = nullptr,
      .wm_capabilities = nullptr,
  };
  xdg_surface_add_listener(m_shell_surface, &surface_listener, this);
  xdg_toplevel_add_listener(m_toplevel, &toplevel_listener, this);
  if (m_decoration_manager)
  {
    static constexpr zxdg_toplevel_decoration_v1_listener decoration_listener = {
        [](void*, zxdg_toplevel_decoration_v1*, uint32_t) {},
    };
    m_decoration =
        zxdg_decoration_manager_v1_get_toplevel_decoration(m_decoration_manager, m_toplevel);
    zxdg_toplevel_decoration_v1_add_listener(m_decoration, &decoration_listener, this);
    zxdg_toplevel_decoration_v1_set_mode(m_decoration,
                                         ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
  }

  m_width = m_windowed_width = std::max(Config::Get(Config::MAIN_RENDER_WINDOW_WIDTH), 1);
  m_height = m_windowed_height = std::max(Config::Get(Config::MAIN_RENDER_WINDOW_HEIGHT), 1);
  m_window_focus = false;
  SetTitle("Podrace");
  xdg_toplevel_set_app_id(m_toplevel, "podrace");
  if (Config::Get(Config::MAIN_FULLSCREEN))
    xdg_toplevel_set_fullscreen(m_toplevel, nullptr);

  // The compositor must configure the toplevel before EGL or Vulkan attaches a buffer.
  wl_surface_commit(m_surface);
  while (!m_configured)
  {
    if (wl_display_dispatch(m_display) < 0)
      return false;
  }
  Common::Wayland::SetSurfaceContentTypeGame(m_display, m_surface);
  if (Config::Get(Config::MAIN_DISABLE_SCREENSAVER))
    UICommon::InhibitScreenSaver(true);
  InputCommon::Shortcuts::Get().SetPolling(true);
  Orca::Status::SetShortcutsAvailable(true);
  return true;
}

void PlatformWayland::Configure(int width, int height, wl_array* states)
{
  m_next_width = width;
  m_next_height = height;
  bool focused = false;
  bool fullscreen = false;
  const auto* values = static_cast<const uint32_t*>(states->data);
  for (size_t i = 0; i < states->size / sizeof(*values); ++i)
  {
    focused |= values[i] == XDG_TOPLEVEL_STATE_ACTIVATED;
    fullscreen |= values[i] == XDG_TOPLEVEL_STATE_FULLSCREEN;
  }
  if (m_window_focus.exchange(focused) != focused)
    InputCommon::Shortcuts::Get().SetFocus(focused);
  m_window_fullscreen = fullscreen;
}

// Controller mappings run through the shared Wayland input backend. Listen on the window
// thread for frontend actions, including replay controls while emulation is paused.
void PlatformWayland::UpdateSeat(uint32_t capabilities)
{
  if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) && !m_keyboard)
  {
    static constexpr wl_keyboard_listener listener = {
        .keymap = [](void*, wl_keyboard*, uint32_t, int32_t fd, uint32_t) { close(fd); },
        .enter =
            [](void* data, wl_keyboard*, uint32_t, wl_surface*, wl_array* keys) {
              auto& self = *static_cast<PlatformWayland*>(data);
              const auto* values = static_cast<const uint32_t*>(keys->data);
              for (size_t i = 0; i < keys->size / sizeof(*values); ++i)
              {
                self.m_left_shift |= values[i] == KEY_LEFTSHIFT;
                self.m_right_shift |= values[i] == KEY_RIGHTSHIFT;
                self.m_left_alt |= values[i] == KEY_LEFTALT;
                self.m_right_alt |= values[i] == KEY_RIGHTALT;
              }
            },
        .leave =
            [](void* data, wl_keyboard*, uint32_t, wl_surface*) {
              auto& self = *static_cast<PlatformWayland*>(data);
              self.m_left_shift = self.m_right_shift = self.m_left_alt = self.m_right_alt = false;
            },
        .key =
            [](void* data, wl_keyboard*, uint32_t, uint32_t, uint32_t key, uint32_t state) {
              static_cast<PlatformWayland*>(data)->UpdateKey(
                  key, state == WL_KEYBOARD_KEY_STATE_PRESSED);
            },
        .modifiers = [](void*, wl_keyboard*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {},
        .repeat_info = [](void*, wl_keyboard*, int32_t, int32_t) {},
    };
    m_keyboard = wl_seat_get_keyboard(m_seat);
    wl_keyboard_add_listener(m_keyboard, &listener, this);
  }
  else if (!(capabilities & WL_SEAT_CAPABILITY_KEYBOARD) && m_keyboard)
  {
    wl_keyboard_release(m_keyboard);
    m_keyboard = nullptr;
    m_left_shift = m_right_shift = m_left_alt = m_right_alt = false;
  }

  if ((capabilities & WL_SEAT_CAPABILITY_POINTER) && !m_pointer && Rollback::LinkReplay::Enabled())
  {
    static constexpr wl_pointer_listener listener = [] {
      wl_pointer_listener callbacks{};
      callbacks.enter = [](void* data, wl_pointer*, uint32_t, wl_surface*, wl_fixed_t x,
                           wl_fixed_t y) {
        auto& self = *static_cast<PlatformWayland*>(data);
        self.m_pointer_x = wl_fixed_to_double(x);
        self.m_pointer_y = wl_fixed_to_double(y);
        if (self.m_width > 0 && self.m_height > 0)
          Rollback::LinkReplay::PointerMove(static_cast<float>(self.m_pointer_x / self.m_width),
                                            static_cast<float>(self.m_pointer_y / self.m_height));
      };
      callbacks.leave = [](void*, wl_pointer*, uint32_t, wl_surface*) {
        Rollback::LinkReplay::PointerMove(-1.0f, -1.0f);
      };
      callbacks.motion = [](void* data, wl_pointer*, uint32_t, wl_fixed_t x, wl_fixed_t y) {
        auto& self = *static_cast<PlatformWayland*>(data);
        self.m_pointer_x = wl_fixed_to_double(x);
        self.m_pointer_y = wl_fixed_to_double(y);
        if (self.m_width > 0 && self.m_height > 0)
          Rollback::LinkReplay::PointerMove(static_cast<float>(self.m_pointer_x / self.m_width),
                                            static_cast<float>(self.m_pointer_y / self.m_height));
      };
      callbacks.button = [](void* data, wl_pointer*, uint32_t, uint32_t, uint32_t button,
                            uint32_t state) {
        auto& self = *static_cast<PlatformWayland*>(data);
        if (button == BTN_LEFT && self.m_width > 0 && self.m_height > 0)
        {
          Rollback::LinkReplay::PointerButton(
              static_cast<float>(self.m_pointer_x / self.m_width),
              static_cast<float>(self.m_pointer_y / self.m_height),
              state == WL_POINTER_BUTTON_STATE_PRESSED);
        }
      };
      callbacks.axis = [](void*, wl_pointer*, uint32_t, uint32_t, wl_fixed_t) {};
      callbacks.frame = [](void*, wl_pointer*) {};
      callbacks.axis_source = [](void*, wl_pointer*, uint32_t) {};
      callbacks.axis_stop = [](void*, wl_pointer*, uint32_t, uint32_t) {};
      callbacks.axis_discrete = [](void*, wl_pointer*, uint32_t, int32_t) {};
      return callbacks;
    }();
    m_pointer = wl_seat_get_pointer(m_seat);
    wl_pointer_add_listener(m_pointer, &listener, this);
  }
  else if (!(capabilities & WL_SEAT_CAPABILITY_POINTER) && m_pointer)
  {
    wl_pointer_release(m_pointer);
    m_pointer = nullptr;
  }
}

// The compositor confirms the change in its next configure (Configure sets m_window_fullscreen).
void PlatformWayland::ToggleFullscreen()
{
  if (m_window_fullscreen)
    xdg_toplevel_unset_fullscreen(m_toplevel);
  else
    xdg_toplevel_set_fullscreen(m_toplevel, nullptr);
}

void PlatformWayland::UpdateKey(uint32_t key, bool pressed)
{
  switch (key)
  {
  case KEY_LEFTSHIFT:
    m_left_shift = pressed;
    return;
  case KEY_RIGHTSHIFT:
    m_right_shift = pressed;
    return;
  case KEY_LEFTALT:
    m_left_alt = pressed;
    return;
  case KEY_RIGHTALT:
    m_right_alt = pressed;
    return;
  }
  if (!pressed)
    return;

  auto& system = Core::System::GetInstance();
  const bool shift = m_left_shift || m_right_shift;
  if (Rollback::LinkReplay::Enabled())
  {
    if (key == KEY_F)
    {
      RequestFullscreenToggle();
      return;
    }
    using RK = Rollback::LinkReplay::ReplayKey;
    std::optional<RK> rk;
    switch (key)
    {
    case KEY_SPACE: rk = RK::Space; break;
    case KEY_K: rk = RK::K; break;
    case KEY_J: rk = RK::J; break;
    case KEY_L: rk = RK::L; break;
    case KEY_LEFT: rk = RK::Left; break;
    case KEY_RIGHT: rk = RK::Right; break;
    case KEY_COMMA: rk = RK::Comma; break;
    case KEY_DOT: rk = RK::Period; break;
    case KEY_MINUS: case KEY_LEFTBRACE: rk = RK::Minus; break;
    case KEY_EQUAL: case KEY_RIGHTBRACE: rk = RK::Plus; break;
    case KEY_0: rk = RK::Zero; break;
    case KEY_N: rk = RK::N; break;
    case KEY_P: rk = RK::P; break;
    case KEY_PAGEUP: rk = RK::PageUp; break;
    case KEY_PAGEDOWN: rk = RK::PageDown; break;
    case KEY_HOME: rk = RK::Home; break;
    case KEY_Q: rk = RK::Q; break;
    case KEY_ESC: rk = RK::Escape; break;
    default: break;
    }
    if (rk && Rollback::LinkReplay::KeyEvent(*rk, false))
      return;
  }
  if (key == KEY_ESC)
    RequestShutdown();
  else if (key == KEY_ENTER && (m_left_alt || m_right_alt))
  {
    RequestFullscreenToggle();
  }
  else if (key >= KEY_F1 && key <= KEY_F8)
  {
    const int slot = key - KEY_F1 + 1;
    if (shift)
      State::Save(system, slot);
    else
      State::Load(system, slot);
  }
  else if (key == KEY_F9)
    Core::SaveScreenShot();
  else if (key == KEY_F10)
    Core::SetState(system, Core::GetState(system) == Core::State::Running ? Core::State::Paused :
                                                                            Core::State::Running);
  else if (key == KEY_F11)
    State::LoadLastSaved(system);
  else if (key == KEY_F12)
  {
    if (shift)
      State::UndoLoadState(system);
    else
      State::UndoSaveState(system);
  }
}

bool PlatformWayland::DispatchEvents()
{
  if (wl_display_dispatch_pending(m_display) < 0)
    return false;

  // The renderer and input devices share this display and use their own queues. Reserve
  // the display read before polling so a renderer read cannot race this one.
  if (wl_display_prepare_read(m_display) != 0)
    return true;

  const int flushed = wl_display_flush(m_display);
  if (flushed < 0 && errno != EAGAIN)
  {
    wl_display_cancel_read(m_display);
    return false;
  }

  pollfd fd{wl_display_get_fd(m_display), short(POLLIN | (flushed < 0 ? POLLOUT : 0)), 0};
  const int ready = poll(&fd, 1, 1);
  if (ready > 0 && (fd.revents & POLLIN))
    return wl_display_read_events(m_display) == 0;

  wl_display_cancel_read(m_display);
  return (ready >= 0 || errno == EINTR) && !(fd.revents & (POLLERR | POLLHUP | POLLNVAL));
}

void PlatformWayland::MainLoop()
{
  while (IsRunning())
  {
    UpdateRunningFlag();
    Core::HostDispatchJobs(Core::System::GetInstance());
    if (!DispatchEvents())
      Stop();
    if (m_resize_pending && g_presenter)
    {
      m_resize_pending = false;
      g_controller_interface.SetRenderSurfaceSize(m_width, m_height, 1.0f);
      g_presenter->ResizeSurface(m_width, m_height);
    }
  }
}

void PlatformWayland::SetTitle(const std::string& title)
{
  xdg_toplevel_set_title(m_toplevel, title.c_str());
}

WindowSystemInfo PlatformWayland::GetWindowSystemInfo() const
{
  WindowSystemInfo wsi{WindowSystemType::Wayland, m_display, m_surface, m_surface};
  wsi.render_surface_width = m_width;
  wsi.render_surface_height = m_height;
  return wsi;
}
}  // namespace

std::unique_ptr<Platform> Platform::CreateWaylandPlatform()
{
  return std::make_unique<PlatformWayland>();
}
