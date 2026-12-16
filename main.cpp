#include "CarlaEngine.hpp"
#include "CarlaHost.h"
#include "CarlaUtils.h"
#include "DistrhoUtils.hpp"
#include "SDL_events.h"
#include "SDL_gamecontroller.h"
#include "SDL_joystick.h"
#include "SDL_keycode.h"
#include "SDL_pixels.h"
#include "SDL_stdinc.h"
#include "SDL_video.h"
#include "extra/Time.hpp"
#include <X11/Xlib.h>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <atomic>
#include <csignal>
# include <sched.h>
#include <vector>
# define SCHED_RESET_ON_FORK 0x40000000

#include "CarlaBackend.h"
#include "CarlaPluginUI.hpp"
#include "carla_host.hpp"
#include "CarlaBackendUtils.hpp"
#include "extra/Sleep.hpp"

#include "SDL.h"
#include "SDL_syswm.h"
#include "SDL_ttf.h"

//---------------------------------------------------------------------------------------------------------------------
// Signal handler
static CarlaHost* gHost;
static std::atomic<bool> terminate{false};

static void signalHandler(const int sig)
{
  switch (sig)
  {
    case SIGINT:
    case SIGTERM:
      terminate = true;
      if ((gHost != nullptr) && (gHost->handle != nullptr))
        gHost->SignalTerminate();
      break;
    case SIGUSR1:
      if ((gHost != nullptr) && (gHost->handle != nullptr))
        gHost->SignalSave();
      break;
  }
}

void setUpSignals()
{
  struct sigaction sig;
  carla_zeroStruct(sig);
  sig.sa_handler = signalHandler;
  sig.sa_flags   = SA_RESTART;
  sigemptyset(&sig.sa_mask);
  sigaction(SIGTERM, &sig, nullptr);
  sigaction(SIGINT, &sig, nullptr);
  sigaction(SIGUSR1, &sig, nullptr);
}


static void _engineCallback(void* const ptr, const EngineCallbackOpcode action, uint pluginId, int value1, int value2, int value3, float valuef, const char* const valueStr)
{
  carla_stdout("_engineCallback(%p, %i:%s, %u, %i, %i, %i, %f, %s)",
                 ptr, action, EngineCallbackOpcode2Str(action), pluginId, value1, value2, value3, valuef, valueStr);

  CarlaHost* const host = (CarlaHost*)(ptr);
  CARLA_SAFE_ASSERT_RETURN(host != nullptr,);

  switch (action)
  {
    case ENGINE_CALLBACK_ENGINE_STARTED:
      host->processMode   = static_cast<EngineProcessMode>(value1);
      host->transportMode = static_cast<EngineTransportMode>(value2);
      break;
    case ENGINE_CALLBACK_PROCESS_MODE_CHANGED:
      host->processMode   = static_cast<EngineProcessMode>(value1);
      break;
    case ENGINE_CALLBACK_TRANSPORT_MODE_CHANGED:
      host->transportMode  = static_cast<EngineTransportMode>(value1);
      host->transportExtra = valueStr;
      break;
    default:
      break;
  }

  // TODO
  switch (action)
  {
    case ENGINE_CALLBACK_ENGINE_STARTED:
      CARLA_SAFE_ASSERT_INT_RETURN(value3 >= 0, value3,);
      host->EngineStartedCallback(pluginId, value1, value2, static_cast<uint>(value3), valuef, valueStr);
      break;
    case ENGINE_CALLBACK_ENGINE_STOPPED:
      host->EngineStoppedCallback();
      terminate = true;
      break;

    // FIXME
    default:
      break;
  }
}

static const char* _fileCallback(void*, const FileCallbackOpcode action, const bool isDir, const char* const title, const char* const filter)
{
  const char* fileRet = "";
  return fileRet;
}

class WindowCallbacks : public CarlaPluginUI::Callback {
public:
    bool requestClose = false;
    void handlePluginUIClosed() override {
        printf("handlePluginUIClosed\n");
        requestClose = true;
    }
    void handlePluginUIResized(uint width, uint height) override {
        printf("handlePluginUIResized\n");
    }
};

struct Carla {
  CarlaHost host;
  CarlaEngine* eng;

  Carla() {
    const std::string libFolder(carla_get_library_folder());

    carla_stdout("Carla %s started, status:", CARLA_VERSION_STRING);
    carla_stdout("  Binary dir:     %s", libFolder.c_str());
    carla_stdout("  Resources dir:  %s", libFolder.c_str());

    host.isControl = false;
    host.isPlugin  = false;

    setUpSignals();

    // reset scheduler to normal mode
    struct sched_param sparam;
    carla_zeroStruct(sparam);
    sched_setscheduler(0, SCHED_OTHER|SCHED_RESET_ON_FORK, &sparam);

    // try niceness first, if it fails, try SCHED_RR
    if (nice(-5) < 0)
    {
        sparam.sched_priority = (sched_get_priority_max(SCHED_RR) + sched_get_priority_min(SCHED_RR*7)) / 8;

        if (sparam.sched_priority > 0)
        {
            if (sched_setscheduler(0, SCHED_RR|SCHED_RESET_ON_FORK, &sparam) < 0)
            {
                String error(std::strerror(errno));
                carla_stderr("Failed to set high priority, error %i: %s", errno, error.buffer());
            }
        }
    }

    host.handle = carla_standalone_host_init();

    carla_set_engine_callback(host.handle, _engineCallback, &host);
    carla_set_file_callback(host.handle, _fileCallback, nullptr);

    // carla_set_engine_option(host.handle, ENGINE_OPTION_PATH_BINARIES, 0, "/mnt/DATA/Programmation/Carla/bin");
    // carla_set_engine_option(host.handle, ENGINE_OPTION_PATH_RESOURCES, 0, "/mnt/DATA/Programmation/Carla/bin/resources");

    loadHostSettings(host);
    // setHostSettings(host);
    auto audioDriver = setEngineSettings(host);

    if (! carla_engine_init(host.handle, audioDriver.c_str(), "Carla"))
    {
      carla_stdout("Engine failed to initialize, possible reasons:\n%s", carla_get_last_error(host.handle));
    }

    carla_set_engine_option(host.handle,
                                          CARLA_BACKEND_NAMESPACE::ENGINE_OPTION_FRONTEND_UI_SCALE,
                                          static_cast<int>(1.0*1000+0.5),
                                          nullptr);

    std::string projectFile("/home/xox/Programmation/carla-minimal/project2.carxp");
    if (! carla_load_project(host.handle, projectFile.c_str()))
    {
      carla_stdout("Failed to load selected project file, possible reasons:\n%s", carla_get_last_error(host.handle));
      carla_engine_close(host.handle);
      std::exit(1);
    }
    // int64_t uniqueId = 0;
    // if (carla_add_plugin(host.handle, CarlaBackend::BINARY_POSIX64,
    //                     CarlaBackend::PLUGIN_LV2, "(none)", nullptr,
    //                     "https://distrho.kx.studio/plugins/oneknob#BrickWallLimiter", uniqueId, nullptr,
    //                     CARLA_BACKEND_NAMESPACE::PLUGIN_OPTIONS_NULL)) {
    //   printf("Plugin instantiated\n");
    // }

    // const CarlaPluginInfo* const pluginInfo = carla_get_plugin_info(host.handle, 0);
    // bool hasCustomUI = pluginInfo->hints & CARLA_BACKEND_NAMESPACE::PLUGIN_HAS_CUSTOM_UI;
    eng = carla_get_engine_from_handle(host.handle);

    // carla_set_active(host.handle, 0, true);
    // carla_set_engine_option(host.handle, CARLA_BACKEND_NAMESPACE::ENGINE_OPTION_PLUGINS_ARE_STANDALONE, 1, nullptr);
    indexPlugins();
    carla_stdout("Carla ready!");
  }

  struct Plugin {
    int id = -1;
    PluginType type;
    std::string name;
    uint hints;
    struct Parameter {
      const CarlaParameterInfo* info;
      const ParameterData* data;
      const ParameterRanges* ranges;
    };

    int parameters_count = 0;
    std::vector<Parameter> parameters;

    Plugin(int id, PluginType type, const char* name, int parameters_count, uint hints)
      : id(id), type(type), name(name), parameters_count(parameters_count), hints(hints) {
      
    }
  };
  std::vector<Plugin> plugins;

  void indexPlugins() {
    auto n = carla_get_current_plugin_count(host.handle);
    const CarlaPluginInfo* pluginInfo;
    for (int i = 0; i < n; i++) {
      pluginInfo = carla_get_plugin_info(host.handle, i);
      auto count = carla_get_parameter_count(host.handle, i);
      d_stdout("%d -> %s %s Parameters: %d", i, PluginType2Str(pluginInfo->type), pluginInfo->name, count);
      plugins.emplace_back(i, pluginInfo->type, pluginInfo->name, count, pluginInfo->hints);
      auto params = plugins.back().parameters;
      
      for (int pa = 0; pa < count; pa++) {
        auto info   = carla_get_parameter_info(host.handle, i, pa);
        auto data   = carla_get_parameter_data(host.handle, i, pa);
        auto ranges = carla_get_parameter_ranges(host.handle, i, pa);
        auto value  = carla_get_current_parameter_value(host.handle, i, pa);
        // auto text   = carla_get_parameter_text(host.handle, i, pa);
        auto text   = "";

        d_stdout("%3d  %-30s %-12s = %g [%s]  min=%g max=%g def=%g rindex=%d", i, info->name, info->symbol, value, text, ranges->min, ranges->max, ranges->def, data->rindex);
        
        params.push_back(Plugin::Parameter{info, data, ranges});
      }
    }
  }

  void quit() {
    printf("Carla ~\n");
    carla_engine_close(host.handle);
  }
};

struct SDLHost {
  SDL_Window *window;
  SDL_Renderer *renderer;
  SDL_Surface *surface;
  Display *display;
  SDL_SysWMinfo info;
  SDL_Texture* caption;
  SDL_Rect text_size;

  WindowCallbacks mcb;

  std::vector<std::pair<uint, CarlaPluginUI*>> windows;
  std::vector<std::pair<uint, CarlaPluginUI*>>::iterator win_it;
  
  SDLHost() {
    SDL_SetHint(SDL_HINT_VIDEODRIVER, "x11");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_GAMECONTROLLER) < 0) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Couldn't initialize SDL: %s", SDL_GetError());
        return;
    }
    printf("SDL INIT OK DRIVER = %s\n", SDL_GetCurrentVideoDriver());
    if (SDL_CreateWindowAndRenderer(640, 480, 0, &window, &renderer)) { // SDL_WINDOW_BORDERLESS
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Couldn't create window and renderer: %s", SDL_GetError());
      return;
    }
    SDL_VERSION(&info.version);
    if (SDL_GetWindowWMInfo(window,&info)) {
      display = info.info.x11.display;
      printf("X11 WINDOW OKAY %lu\n", info.info.x11.window);
    }

    XSetWindowBackground(display, info.info.x11.window, BlackPixel(display, 0));

    TTF_Init();
    auto font = TTF_OpenFont("/home/xox/Programmation/carla-minimal/hitroad.ttf", 24);
    auto text = TTF_RenderText_Shaded(font, "Hello world", SDL_Color{255,255,255,255}, SDL_Color{0,0,0,255});
    text_size = SDL_Rect{0,0, text->w, text->h};
    caption = SDL_CreateTextureFromSurface(renderer, text);
    SDL_FreeSurface(text);
    TTF_CloseFont(font);

    d_stdout("Game Controllers: %d", SDL_NumJoysticks());
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        if (SDL_IsGameController(i)) {
            SDL_GameControllerOpen(i);
            d_stdout("Okay!");
        }
    }
  }

  void quit() {
    for (auto &w : windows) {
      w.second->hide();
      delete w.second;
    }

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);

    SDL_DestroyTexture(caption);
    TTF_Quit();
    SDL_Quit();
  }

  CarlaPluginUI* newPluginWindow(uint pluginId, bool reparent = true) {
    CarlaPluginUI* win = CarlaPluginUI::newX11(&mcb, 0, true, true, true);
    windows.push_back(std::make_pair(pluginId, win));
    
    win->setTitle("Plugin UI");
    if (reparent) {
      int ret = XReparentWindow(info.info.x11.display, (Window)win->getPtr(), info.info.x11.window, 0, 0);
      XSync(info.info.x11.display, False);
      d_stdout("reparented -> %d", ret);
    }
    win->setSize(640, 480, true, true);
    return win;
  }

  CarlaPluginUI* getWindow(uint pluginId) {
    for (auto &w : windows) {
      if (w.first == pluginId) {
        return w.second;
      }
    }
    return nullptr;
  }

  void embedPlugin(CarlaHostHandle handle, uint pluginId, void* win, bool resize = true) {
    carla_embed_custom_ui(handle, pluginId, win);
    getWindow(pluginId)->setSize(640, 480, true, true);

    if (resize) {
      Window root;
      Window parent;
      Window* children;
      unsigned int children_count;
      XQueryTree(info.info.x11.display, (Window)win, &root, &parent, &children, &children_count);
      if (children_count > 0) {
        XResizeWindow(info.info.x11.display, children[0], 640, 480);
      }
    }
    // carla_show_custom_ui(handle, pluginId, true);
  }

  void embedAllPlugins(Carla* c) {
    for (int plugin = 0; plugin < c->plugins.size(); plugin++) {
      auto w = newPluginWindow(plugin);
      bool resizable = (c->plugins[plugin].hints & PLUGIN_HAS_CUSTOM_RESIZABLE_UI);
      d_stdout("%s resizable! %d", c->plugins[plugin].name.c_str(), resizable);
      embedPlugin(c->host.handle, plugin, w->getPtr(), resizable);
    }
    win_it = windows.begin();
  }

  void showPlugin(uint pluginId) {
    for (auto &w : windows) {
      if (w.first == pluginId) {
        w.second->show();
        d_stdout("shown %d", pluginId);
        return;
      }
    }
  }

  void hidePlugin(uint pluginId) {
    for (auto &w : windows) {
      if (w.first == pluginId) {
        w.second->hide();
        d_stdout("hid %d", pluginId);
        return;
      }
    }
  }

  SDL_Rect tex = SDL_Rect{0,0,0,0};
  void gui() {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_QUIT) {
        terminate = true;
        return;
      }
      bool action = ((event.type == SDL_CONTROLLERBUTTONDOWN) || (event.type == SDL_KEYDOWN));
      // d_stdout("%d", action);
      if (action) {
        uint8_t direction = -1;
        if (((event.type == SDL_KEYDOWN) && (event.key.keysym.sym == SDLK_SPACE))) {
        } else if (((event.type == SDL_CONTROLLERBUTTONDOWN) && (event.cbutton.button == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) ||
            ((event.type == SDL_KEYDOWN) && (event.key.keysym.sym == SDLK_RIGHT))) {
            direction = 2;
        } else if (((event.type == SDL_CONTROLLERBUTTONDOWN) && (event.cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) ||
            ((event.type == SDL_KEYDOWN) && (event.key.keysym.sym == SDLK_LEFT))) {
            direction = 1;
        }
        // d_stdout("DIRECTION %d", direction);
        if (direction == 2) {
          if (*win_it != windows.back()) {
            hidePlugin(win_it->first);
            XClearArea(info.info.x11.display, info.info.x11.window, 0, 0, 0, 0, False);
            win_it += 1;
            d_stdout("R1 to %d", win_it->first);
            showPlugin(win_it->first);
          }
        } else if (direction == 1) {
          if (*win_it != windows.front()) {
            hidePlugin(win_it->first);
            XClearArea(info.info.x11.display, info.info.x11.window, 0, 0, 0, 0, False);
            win_it -= 1;
            d_stdout("L1 to %d", win_it->first);
            showPlugin(win_it->first);
          }
        }
      }
    }
    SDL_SetRenderDrawColor(renderer, 0x00, 0x00, 0x00, 0x00);
    SDL_RenderClear(renderer);

    tex.x = tex.y = 0;
    tex.w = text_size.w;
    tex.h = text_size.h;
    SDL_RenderCopy(renderer, caption, NULL, &tex);

    SDL_RenderPresent(renderer);
    for (auto &w : windows) {
      w.second->idle();
    }
  }
};

int main(int argc, char const *argv[])
{
  std::unique_ptr<Carla> c;
  c = std::make_unique<Carla>();
  SDLHost h;
  gHost = &(c->host);
  h.embedAllPlugins(c.get());
  if (h.win_it->first == 0)
    h.showPlugin(0);
  
  uint32_t last_engine_idle = d_gettime_ms();
  while (carla_is_engine_running(gHost->handle) && ! terminate)
  {
    h.gui();
    if (((float)(d_gettime_ms() - last_engine_idle) > 1.0/30.0) && ! terminate) {
      carla_engine_idle(gHost->handle);
      last_engine_idle = d_gettime_ms();
    }
  }
  carla_engine_idle(gHost->handle);

  c->quit();
  d_stdout("carla quit done");
  c.reset();
  h.quit();
  d_stdout("sdl quit done");

  std::exit(0);
}
