/* ZAKSIM - windows of SDL3: the monitor and the debugger
 *
 * Each window has its own context of Dear ImGui. */

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include <SDL3/SDL.h>

#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include "panels.h"

extern "C" {
#include "gui.h"
#include "state.h"

extern const unsigned char gui_font[];
extern const unsigned int gui_fontSize;
}

/* Simulate in small steps to keep serial ports responsive */
#define SLICE (MACHINE_HZ / 1000)

/* The longest time to catch up, e.g. after the host was suspended */
#define MAX_LAG_NS (100 * SDL_NS_PER_MS)

#define FONT_SIZE 13.f

/* Sound waiting for the device, in samples */
#define SOUND_LEAD (AY_RATE * 40 / 1000)
#define SOUND_MAX  (AY_RATE * 150 / 1000)

/* Files chosen in dialogs */
enum class File { rom, floppy0, floppy1, cf, symbols, screenshot, memory, loadState, saveState };

struct Window {
	SDL_Window *window = nullptr;
	SDL_Renderer *renderer = nullptr;
	ImGuiContext *context = nullptr;
	std::string iniPath;

	bool open(const char *title, float width, float height, const char *ini);
	void begin();
	void end();
	void close();
	SDL_WindowID id() const { return SDL_GetWindowID(window); }
};

struct Gui {
	Session session;
	Panels panels;
	struct machine *m;
	const struct gui_options *options;

	Window monitor, debugger;
	SDL_Texture *screen = nullptr;
	SDL_AudioStream *sound = nullptr;
	Uint32 fileEvent = 0;

	double speed;
	bool mute;
	bool readOnly;
	bool visible = false; /* the debugger */
	bool quit = false;

	std::string title;
	std::string error;    /* shown in a dialog */
	std::string connection[2];
	int tcpPort[2] = { 5000, 5001 };
	char device[2][128] = { "/dev/ttyUSB0", "/dev/ttyUSB1" };

	/* Measured speed */
	Uint64 measureTime = 0, measureCycles = 0;
	double measured = 0;

	Gui(struct debug *debug, const struct gui_options *o);

	bool open();
	void close();
	void loop();
	void events();
	void key(const SDL_KeyboardEvent *event);
	void show(bool on);
	void drawMonitor();
	void drawDebugger();
	void menu();
	void serialMenu(unsigned line, const char *name);
	void connect(unsigned line, const std::string &spec);
	void ask(File what);
	void chosen(File what, const char *path);
	void drop(const char *path);
	void play();
	void updateTitle();
};

/* ---------- Windows ---------- */

bool Window::open(const char *title, float width, float height, const char *ini)
{
	float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
	SDL_Rect area;
	ImFontConfig font;

	scale = (scale > 0) ? scale : 1;
	width *= scale;
	height *= scale;
	if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &area)) {
		width = SDL_min(width, (float)area.w);
		height = SDL_min(height, (float)area.h);
	}
	window = SDL_CreateWindow(title, (int)width, (int)height, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
	if (window == nullptr) {
		return false;
	}
	renderer = SDL_CreateRenderer(window, nullptr);
	if (renderer == nullptr) {
		return false;
	}

	context = ImGui::CreateContext();
	ImGui::SetCurrentContext(context);

	ImGuiIO &io = ImGui::GetIO();
	iniPath = (ini != nullptr) ? ini : "";
	io.IniFilename = iniPath.empty() ? nullptr : iniPath.c_str();
	io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
	io.ConfigDockingWithShift = false;
	font.FontDataOwnedByAtlas = false;
	io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char *>(gui_font), (int)gui_fontSize, FONT_SIZE, &font);

	ImGui::StyleColorsDark();
	ImGuiStyle &style = ImGui::GetStyle();
	style.Colors[ImGuiCol_WindowBg] = ImVec4(.14f, .14f, .14f, 1);
	style.Colors[ImGuiCol_PopupBg] = ImVec4(.1f, .1f, .1f, 1);
	style.Colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, .4f);
	style.WindowRounding = 0;
	style.FrameRounding = 3;
	style.TabRounding = 3;
	style.WindowPadding = ImVec2(8, 6);
	style.ItemSpacing = ImVec2(8, 3);
	style.CellPadding = ImVec2(4, 1);
	style.DockingSeparatorSize = 3;
	style.WindowMenuButtonPosition = ImGuiDir_None;
	style.ScaleAllSizes(scale);
	style.FontScaleDpi = scale;

	return ImGui_ImplSDL3_InitForSDLRenderer(window, renderer) && ImGui_ImplSDLRenderer3_Init(renderer);
}

void Window::begin()
{
	ImGui::SetCurrentContext(context);
	ImGui_ImplSDLRenderer3_NewFrame();
	ImGui_ImplSDL3_NewFrame();
	ImGui::NewFrame();
}

void Window::end()
{
	const ImGuiIO &io = ImGui::GetIO();

	ImGui::Render();
	SDL_SetRenderScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
	SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
	SDL_RenderClear(renderer);
	ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
	SDL_RenderPresent(renderer);
}

void Window::close()
{
	if (context != nullptr) {
		ImGui::SetCurrentContext(context);
		if (ImGui::GetIO().BackendRendererUserData != nullptr) {
			ImGui_ImplSDLRenderer3_Shutdown();
		}
		if (ImGui::GetIO().BackendPlatformUserData != nullptr) {
			ImGui_ImplSDL3_Shutdown();
		}
		ImGui::DestroyContext(context);
	}
	SDL_DestroyRenderer(renderer);
	SDL_DestroyWindow(window);
	context = nullptr;
	renderer = nullptr;
	window = nullptr;
}

/* ---------- Life cycle ---------- */

Gui::Gui(struct debug *debug, const struct gui_options *o) : session(debug), panels(session), m(debug->m), options(o),
	speed(o->speed), mute(o->mute), readOnly(o->readOnly)
{
	session.hasRom = o->hasRom;
	session.paused = o->paused;
	for (unsigned i = 0; i < 2; ++i) {
		connection[i] = (o->serial[i] != nullptr) ? o->serial[i] : "none";
	}
}

bool Gui::open()
{
	const SDL_AudioSpec spec = { SDL_AUDIO_S16, 1, AY_RATE };
	SDL_Rect area;
	int scale = options->scale;
	float bars = FONT_SIZE + 6 + FONT_SIZE + 14; /* menu and status */

	SDL_SetAppMetadata("ZAKSIM", nullptr, nullptr);
	if (!SDL_Init(SDL_INIT_VIDEO)) {
		return false;
	}
	fileEvent = SDL_RegisterEvents(1);
	if (scale == 0) {
		float content = SDL_max(SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay()), 1.f);

		scale = (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &area) &&
			(float)area.w >= 2 * VGA_WIDTH * content && (float)area.h >= (2 * VGA_HEIGHT + 2 * bars) * content) ? 2 : 1;
	}
	if (!monitor.open(machine_name(m), (float)(VGA_WIDTH * scale), (float)(VGA_HEIGHT * scale) + bars, nullptr)) {
		return false;
	}
	SDL_SetWindowMinimumSize(monitor.window, VGA_WIDTH / 2, VGA_HEIGHT / 2);
	SDL_SetRenderVSync(monitor.renderer, 1);
	screen = SDL_CreateTexture(monitor.renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, VGA_WIDTH,
		VGA_HEIGHT);
	if (screen == nullptr) {
		return false;
	}

	/* The simulator is useful also without the sound */
	if (SDL_InitSubSystem(SDL_INIT_AUDIO)) {
		sound = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
	}
	if (sound == nullptr) {
		fprintf(stderr, "No sound: %s\n", SDL_GetError());
	}
	else {
		SDL_ResumeAudioStreamDevice(sound);
	}

	if (session.paused) {
		snprintf(session.d->reason, sizeof(session.d->reason), "before the first instruction");
		session.stopped();
		show(true);
	}

	return true;
}

void Gui::close()
{
	SDL_DestroyAudioStream(sound);
	debugger.close();
	SDL_DestroyTexture(screen);
	monitor.close();
	SDL_Quit();
}

/* The debugger may stay open when the computer is running */
void Gui::show(bool on)
{
	if (on && debugger.window == nullptr) {
		char *folder = SDL_GetPrefPath(nullptr, "zaksim");
		std::string ini = (folder != nullptr) ? std::string(folder) + machine_name(m) + ".ini" : "";

		SDL_free(folder);
		if (!debugger.open((std::string(machine_name(m)) + " - debugger").c_str(), 1440, 900, ini.c_str())) {
			fprintf(stderr, "Can't open the debugger: %s\n", SDL_GetError());
			debugger.close();
			return;
		}
	}
	else if (on) {
		SDL_ShowWindow(debugger.window);
	}
	if (on) {
		SDL_RaiseWindow(debugger.window);
		panels.goToPc();
	}
	else if (debugger.window != nullptr) {
		SDL_HideWindow(debugger.window);
		SDL_RaiseWindow(monitor.window);
	}
	visible = on;
}

void Gui::updateTitle()
{
	std::string now = std::string(machine_name(m)) + (session.paused ? " (paused)" : "");

	if (now != title) {
		title = now;
		SDL_SetWindowTitle(monitor.window, title.c_str());
	}
}

/* ---------- Files ---------- */

struct Chosen {
	Gui *gui;
	File what;
};

/* May be called by another thread */
static void SDLCALL onChosen(void *data, const char *const *files, int)
{
	Chosen *chosen = static_cast<Chosen *>(data);
	SDL_Event event = {};

	event.type = chosen->gui->fileEvent;
	event.user.code = (Sint32)chosen->what;
	event.user.data1 = (files != nullptr && files[0] != nullptr) ? SDL_strdup(files[0]) : nullptr;
	event.user.data2 = (files == nullptr) ? SDL_strdup(SDL_GetError()) : nullptr;
	SDL_PushEvent(&event);
	delete chosen;
}

void Gui::ask(File what)
{
	static const SDL_DialogFileFilter rom[] = { { "EPROM images", "bin;rom" }, { "All files", "*" } };
	static const SDL_DialogFileFilter disk[] = { { "Disk images", "img;ima;bin;raw" }, { "All files", "*" } };
	static const SDL_DialogFileFilter symbols[] = { { "Symbols", "map;noi;sym" }, { "All files", "*" } };
	static const SDL_DialogFileFilter picture[] = { { "PNG images", "png" } };
	static const SDL_DialogFileFilter state[] = { { "Saved states", "zakstate" }, { "All files", "*" } };
	static const SDL_DialogFileFilter binary[] = { { "Binary files", "bin" } };
	SDL_Window *parent = (what == File::symbols || what == File::memory) ? debugger.window : monitor.window;
	Chosen *data = new Chosen{ this, what };

	switch (what) {
		case File::rom:
			SDL_ShowOpenFileDialog(onChosen, data, parent, rom, 2, nullptr, false);
			break;
		case File::symbols:
			SDL_ShowOpenFileDialog(onChosen, data, parent, symbols, 2, nullptr, false);
			break;
		case File::screenshot:
			SDL_ShowSaveFileDialog(onChosen, data, parent, picture, 1, "screenshot.png");
			break;
		case File::loadState:
			SDL_ShowOpenFileDialog(onChosen, data, parent, state, 2, nullptr, false);
			break;
		case File::saveState:
			SDL_ShowSaveFileDialog(onChosen, data, parent, state, 2, "machine.zakstate");
			break;
		case File::memory:
			SDL_ShowSaveFileDialog(onChosen, data, parent, binary, 1, "memory.bin");
			break;
		default:
			SDL_ShowOpenFileDialog(onChosen, data, parent, disk, 2, nullptr, false);
			break;
	}
}

void Gui::chosen(File what, const char *path)
{
	char message[512] = "";
	bool ok = true;

	switch (what) {
		case File::rom:
			ok = machine_loadRom(m, path, message, sizeof(message));
			if (ok) {
				session.hasRom = true;
				session.reset();
			}
			break;
		case File::floppy0:
			ok = fdc_insert(&m->fdc, 0, path, readOnly, message, sizeof(message));
			break;
		case File::floppy1:
			ok = fdc_insert(&m->fdc, 1, path, readOnly, message, sizeof(message));
			break;
		case File::cf:
			ok = cf_insert(&m->cf, path, readOnly, message, sizeof(message));
			break;
		case File::symbols:
			ok = debug_loadSymbols(session.d, path, message, sizeof(message));
			break;
		case File::loadState: {
			struct state_disks disks = { { nullptr, nullptr }, nullptr, readOnly };

			ok = state_load(m, path, true, &disks, message, sizeof(message));
			if (ok) {
				session.replaced("state loaded");
			}
			break;
		}
		case File::saveState:
			ok = state_save(m, path, message, sizeof(message));
			break;
		case File::screenshot: {
			SDL_Surface *surface = SDL_CreateSurface(VGA_WIDTH, VGA_HEIGHT, SDL_PIXELFORMAT_RGB24);

			ok = surface != nullptr;
			for (int y = 0; ok && y < VGA_HEIGHT; ++y) {
				Uint8 *out = (Uint8 *)surface->pixels + y * surface->pitch;

				for (int x = 0; x < VGA_WIDTH; ++x) {
					uint32_t rgb = vga_rgb(m->vga.pixels[y][x]);

					*out++ = (Uint8)(rgb >> 16);
					*out++ = (Uint8)(rgb >> 8);
					*out++ = (Uint8)rgb;
				}
			}
			ok = ok && SDL_SavePNG(surface, path);
			if (!ok) {
				snprintf(message, sizeof(message), "%s", SDL_GetError());
			}
			SDL_DestroySurface(surface);
			break;
		}
		case File::memory: {
			std::vector<uint8_t> data(MACHINE_RAM_SIZE);

			for (uint32_t i = 0; i < MACHINE_RAM_SIZE; ++i) {
				data[i] = machine_peek(m, i);
			}
			ok = SDL_SaveFile(path, data.data(), data.size());
			if (!ok) {
				snprintf(message, sizeof(message), "%s", SDL_GetError());
			}
			break;
		}
	}
	if (!ok) {
		error = message;
	}
}

void Gui::drop(const char *path)
{
	const char *dot = strrchr(path, '.');
	std::string extension = (dot != nullptr) ? dot + 1 : "";

	if (SDL_strcasecmp(extension.c_str(), "map") == 0 || SDL_strcasecmp(extension.c_str(), "noi") == 0 ||
			SDL_strcasecmp(extension.c_str(), "sym") == 0) {
		chosen(File::symbols, path);
	}
	else if (SDL_strcasecmp(extension.c_str(), "bin") == 0 || SDL_strcasecmp(extension.c_str(), "rom") == 0) {
		chosen(File::rom, path);
	}
	else if (SDL_strcasecmp(extension.c_str(), "zakstate") == 0) {
		chosen(File::loadState, path);
	}
	else {
		chosen((m->type == machine_zak180) ? File::floppy1 : File::cf, path);
	}
}

/* ---------- Serial ports ---------- */

void Gui::connect(unsigned line, const std::string &spec)
{
	if (spec == "stdio" && connection[1 - line] == "stdio") {
		error = "The other serial port uses the terminal already.";
		return;
	}
	serial_close(&m->line[line]);
	connection[line] = "none";
	if (!serial_open(&m->line[line], line ? "usb" : "rs232", spec.c_str())) {
		error = "Can't use " + spec + ", the reason is in the terminal.";
		serial_open(&m->line[line], "", "none");
		return;
	}
	m->baud[line] = 0; /* configure it again */
	connection[line] = spec;
}

void Gui::serialMenu(unsigned line, const char *name)
{
	const std::string &now = connection[line];

	if (!ImGui::BeginMenu(name)) {
		return;
	}
	if (ImGui::MenuItem("Not connected", nullptr, now == "none")) {
		connect(line, "none");
	}
	if (ImGui::MenuItem("Terminal (stdio)", nullptr, now == "stdio")) {
		connect(line, "stdio");
	}
	if (ImGui::MenuItem("Pseudoterminal", nullptr, now == "pty")) {
		connect(line, "pty");
	}
	ImGui::Separator();
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
	ImGui::InputInt("##port", &tcpPort[line], 0);
	ImGui::SameLine();
	if (ImGui::MenuItem("TCP port", nullptr, now.compare(0, 4, "tcp:") == 0)) {
		connect(line, "tcp:" + std::to_string(tcpPort[line]));
	}
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
	ImGui::InputText("##device", device[line], sizeof(device[line]));
	ImGui::SameLine();
	if (ImGui::MenuItem("Serial port", nullptr, now[0] == '/')) {
		connect(line, device[line]);
	}
	ImGui::EndMenu();
}

/* ---------- Monitor ---------- */

void Gui::menu()
{
	static const struct {
		const char *name;
		double speed;
	} speeds[] = { { "10%", .1 }, { "50%", .5 }, { "100%", 1 }, { "200%", 2 }, { "400%", 4 }, { "Unlimited", 0 } };
	bool floppies = m->type == machine_zak180;

	if (!ImGui::BeginMainMenuBar()) {
		return;
	}
	if (ImGui::BeginMenu("Machine")) {
		if (ImGui::MenuItem(session.paused ? "Continue" : "Pause", "Pause", false, session.hasRom)) {
			session.paused ? session.resume() : session.pause();
		}
		if (ImGui::MenuItem("Reset", "Ctrl+Alt+R", false, session.hasRom)) {
			session.reset();
		}
		if (ImGui::BeginMenu("Speed")) {
			for (const auto &item : speeds) {
				if (ImGui::MenuItem(item.name, nullptr, speed == item.speed)) {
					speed = item.speed;
				}
			}
			ImGui::EndMenu();
		}
		if (ImGui::MenuItem("Sound", nullptr, !mute)) {
			mute = !mute;
		}
		ImGui::Separator();
		if (ImGui::MenuItem("Load state...")) {
			ask(File::loadState);
		}
		if (ImGui::MenuItem("Save state...", nullptr, false, session.hasRom)) {
			ask(File::saveState);
		}
		ImGui::Separator();
		if (ImGui::MenuItem("Quit")) {
			quit = true;
		}
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("Media")) {
		if (ImGui::MenuItem("Load EPROM image...")) {
			ask(File::rom);
		}
		ImGui::Separator();
		if (floppies) {
			for (unsigned i = 0; i < FDC_DRIVES; ++i) {
				/* Software uses the drive 1, because there is no twist in the cable */
				unsigned drive = FDC_DRIVES - 1 - i;
				const struct image *img = &m->fdc.drive[drive].image;
				std::string insert = "Insert into drive " + std::to_string(drive) + "...";
				std::string eject = "Eject " + std::string(image_isOpen(img) ? panels_fileName(img->path) :
					"drive " + std::to_string(drive)) + "##" + std::to_string(drive);

				if (ImGui::MenuItem(insert.c_str())) {
					ask(drive ? File::floppy1 : File::floppy0);
				}
				if (ImGui::MenuItem(eject.c_str(), nullptr, false, image_isOpen(img))) {
					fdc_eject(&m->fdc, drive);
				}
			}
		}
		else {
			if (ImGui::MenuItem("Insert CF image...")) {
				ask(File::cf);
			}
			std::string eject = "Eject " + std::string(image_isOpen(&m->cf.image) ?
				panels_fileName(m->cf.image.path) : "CF card");
			if (ImGui::MenuItem(eject.c_str(), nullptr, false, image_isOpen(&m->cf.image))) {
				cf_eject(&m->cf);
			}
		}
		ImGui::Separator();
		ImGui::MenuItem("Insert as read only", nullptr, &readOnly);
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("Serial")) {
		serialMenu(1, "USB (ASCI 1)");
		serialMenu(0, "RS-232 (ASCI 0)");
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("View")) {
		bool full = SDL_GetWindowFlags(monitor.window) & SDL_WINDOW_FULLSCREEN;

		for (int i = 1; i <= 3; ++i) {
			std::string name = "Scale " + std::to_string(i) + "x";

			if (ImGui::MenuItem(name.c_str(), nullptr, false, !full)) {
				float ratio = ImGui::GetIO().DisplayFramebufferScale.x;
				float status = ImGui::GetFrameHeight() + ImGui::GetTextLineHeight() + 2 * ImGui::GetStyle().WindowPadding.y;

				SDL_SetWindowSize(monitor.window, (int)((float)(i * VGA_WIDTH) / ratio),
					(int)SDL_ceilf((float)(i * VGA_HEIGHT) / ratio + status));
			}
		}
		if (ImGui::MenuItem("Full screen", "Ctrl+Alt+Enter", full)) {
			SDL_SetWindowFullscreen(monitor.window, !full);
		}
		ImGui::Separator();
		if (ImGui::MenuItem("Save screenshot...")) {
			ask(File::screenshot);
		}
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("Debug")) {
		if (ImGui::MenuItem("Show the debugger", "Ctrl+Alt+D", visible)) {
			show(!visible);
		}
		if (ImGui::MenuItem("Pause in the debugger", nullptr, false, session.hasRom)) {
			session.pause();
			show(true);
		}
		ImGui::EndMenu();
	}
	ImGui::EndMainMenuBar();
}

static void led(const char *name, bool on, ImVec4 colour)
{
	float size = ImGui::GetTextLineHeight();
	ImVec2 p = ImGui::GetCursorScreenPos();

	ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + size * .4f, p.y + size / 2), size * .3f,
		ImGui::GetColorU32(on ? colour : ImVec4(.25f, .25f, .27f, 1)), 16);
	ImGui::Dummy(ImVec2(size * .8f, size));
	ImGui::SameLine(0, size * .3f);
	ImGui::TextUnformatted(name);
	ImGui::SameLine(0, size);
}

void Gui::drawMonitor()
{
	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
		ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoFocusOnAppearing;
	const ImGuiViewport *viewport;
	const char *path;
	bool disk;
	float status, factor, ratio;
	ImVec2 area, size, corner;
	ImDrawList *list;
	void *pixels;
	int pitch;

	if (SDL_LockTexture(screen, nullptr, &pixels, &pitch)) {
		uint32_t palette[16];

		for (unsigned i = 0; i < 16; ++i) {
			palette[i] = 0xff000000 | vga_rgb(i);
		}
		for (int y = 0; y < VGA_HEIGHT; ++y) {
			Uint32 *out = (Uint32 *)((Uint8 *)pixels + y * pitch);

			for (int x = 0; x < VGA_WIDTH; ++x) {
				out[x] = palette[m->vga.pixels[y][x] & 0xf];
			}
		}
		SDL_UnlockTexture(screen);
	}

	monitor.begin();
	menu();

	viewport = ImGui::GetMainViewport();
	status = ImGui::GetTextLineHeight() + 2 * ImGui::GetStyle().WindowPadding.y;
	ratio = ImGui::GetIO().DisplayFramebufferScale.x;

	ImGui::SetNextWindowPos(viewport->WorkPos);
	ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x, viewport->WorkSize.y - status));
	ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32_BLACK);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
	ImGui::Begin("Screen", nullptr, flags);
	ImGui::PopStyleColor();
	area = ImGui::GetWindowSize();
	list = ImGui::GetWindowDrawList();

	/* Keep pixels sharp in sizes that allow it */
	factor = SDL_min(area.x / VGA_WIDTH, area.y / VGA_HEIGHT) * ratio;
	if (factor >= 1 && factor - SDL_floorf(factor) < .02f) {
		factor = SDL_floorf(factor);
	}
	size = ImVec2(factor * VGA_WIDTH / ratio, factor * VGA_HEIGHT / ratio);
	corner = ImGui::GetWindowPos();
	corner.x += SDL_floorf((area.x - size.x) / 2 * ratio) / ratio;
	corner.y += SDL_floorf((area.y - size.y) / 2 * ratio) / ratio;
	if (factor == SDL_floorf(factor)) {
		list->AddCallback(ImGui::GetPlatformIO().DrawCallback_SetSamplerNearest, nullptr);
	}
	list->AddImage((ImTextureID)(intptr_t)screen, corner, ImVec2(corner.x + size.x, corner.y + size.y));
	list->AddCallback(ImGui::GetPlatformIO().DrawCallback_SetSamplerLinear, nullptr);
	if (!session.hasRom) {
		const char *text = "No EPROM. Use Media > Load EPROM image... or drop a file here.";
		ImVec2 length = ImGui::CalcTextSize(text);

		ImGui::SetCursorPos(ImVec2((area.x - length.x) / 2, area.y / 2));
		ImGui::TextUnformatted(text);
	}
	ImGui::End();

	ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x, viewport->WorkPos.y + viewport->WorkSize.y - status));
	ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x, status));
	ImGui::Begin("Status", nullptr, flags);
	ImGui::PopStyleVar();
	if (m->type == machine_zak180) {
		disk = fdc_led(&m->fdc, 0) || fdc_led(&m->fdc, 1);
		path = m->fdc.drive[1].image.path;
		if (!image_isOpen(&m->fdc.drive[1].image)) {
			path = image_isOpen(&m->fdc.drive[0].image) ? m->fdc.drive[0].image.path : "no disk";
		}
	}
	else {
		disk = m->cf.led != 0;
		path = image_isOpen(&m->cf.image) ? m->cf.image.path : "no card";
	}
	led("POWER", session.hasRom, ImVec4(.3f, .9f, .4f, 1));
	led("HALT", m->cpu.halted, ImVec4(1, .3f, .3f, 1));
	led((m->type == machine_zak180) ? "FDD" : "CF", session.hasRom && disk, ImVec4(1, .75f, .2f, 1));
	if (session.paused) {
		ImGui::TextColored(colour::symbol, "Paused");
	}
	else {
		ImGui::TextColored(colour::dim, "%.3f MHz   %.0f%%", MACHINE_HZ / 1e6 * measured, measured * 100);
	}
	ImGui::SameLine(0, ImGui::GetFontSize() * 1.5f);
	ImGui::TextColored(colour::dim, "%s", panels_fileName(path));
	ImGui::End();

	if (!error.empty()) {
		ImGui::OpenPopup("Error");
	}
	ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(.5f, .5f));
	if (ImGui::BeginPopupModal("Error", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
		ImGui::PushTextWrapPos(ImGui::GetFontSize() * 36);
		ImGui::TextUnformatted(error.c_str());
		ImGui::PopTextWrapPos();
		if (ImGui::Button("OK", ImVec2(ImGui::GetFontSize() * 6, 0)) || ImGui::IsKeyPressed(ImGuiKey_Enter, false)) {
			error.clear();
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
	monitor.end();
}

void Gui::drawDebugger()
{
	debugger.begin();
	panels.draw();
	debugger.end();

	switch (session.request) {
		case Request::loadSymbols:
			ask(File::symbols);
			break;
		case Request::saveMemory:
			ask(File::memory);
			break;
		default:
			break;
	}
	session.request = Request::none;
	if (panels.close) {
		panels.close = false;
		show(false);
	}
}

/* ---------- Events ---------- */

void Gui::key(const SDL_KeyboardEvent *event)
{
	bool hotkey = (event->mod & SDL_KMOD_CTRL) && (event->mod & SDL_KMOD_ALT);
	bool first = event->down && !event->repeat;

	if (event->scancode == SDL_SCANCODE_PAUSE || (hotkey && event->scancode == SDL_SCANCODE_P)) {
		if (first && session.hasRom) {
			session.paused ? session.resume() : session.pause();
		}
	}
	else if (hotkey && event->scancode == SDL_SCANCODE_R) {
		if (first && session.hasRom) {
			session.reset();
		}
	}
	else if (hotkey && event->scancode == SDL_SCANCODE_D) {
		if (first) {
			show(!visible);
		}
	}
	else if (hotkey && event->scancode == SDL_SCANCODE_RETURN) {
		if (first) {
			SDL_SetWindowFullscreen(monitor.window, !(SDL_GetWindowFlags(monitor.window) & SDL_WINDOW_FULLSCREEN));
		}
	}
	else if (event->windowID == monitor.id()) {
		ImGui::SetCurrentContext(monitor.context);
		if (!event->down || (!ImGui::GetIO().WantTextInput && error.empty() && !session.paused)) {
			/* SDL scancodes are USB HID usages */
			keyboard_key(&m->keyboard, event->scancode, event->down);
		}
	}
}

void Gui::events()
{
	SDL_Event event;

	while (SDL_PollEvent(&event)) {
		for (const Window *w : { &monitor, &debugger }) {
			if (w->context != nullptr) {
				ImGui::SetCurrentContext(w->context);
				ImGui_ImplSDL3_ProcessEvent(&event);
			}
		}

		if (event.type == fileEvent) {
			char *path = static_cast<char *>(event.user.data1), *message = static_cast<char *>(event.user.data2);

			if (path != nullptr) {
				chosen((File)event.user.code, path);
			}
			else if (message != nullptr) {
				error = message;
			}
			SDL_free(path);
			SDL_free(message);
			continue;
		}

		switch (event.type) {
			case SDL_EVENT_QUIT:
				quit = true;
				break;

			case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
				if (event.window.windowID == monitor.id()) {
					quit = true;
				}
				else {
					show(false);
				}
				break;

			case SDL_EVENT_WINDOW_FOCUS_LOST:
				/* Releases go to another window */
				keyboard_releaseAll(&m->keyboard);
				break;

			case SDL_EVENT_DROP_FILE:
				drop(event.drop.data);
				break;

			case SDL_EVENT_KEY_DOWN:
			case SDL_EVENT_KEY_UP:
				key(&event.key);
				break;

			default:
				break;
		}
	}
}

/* ---------- Simulation ---------- */

void Gui::play()
{
	static const int16_t silence[SOUND_LEAD] = {};
	int16_t samples[2048];
	size_t count;
	int queued;

	if (sound != nullptr && speed > 0) {
		SDL_SetAudioStreamFrequencyRatio(sound, (float)SDL_clamp(speed, .05, 20.));
	}
	while ((count = ay_samples(&m->ay, samples, SDL_arraysize(samples))) != 0) {
		if (sound == nullptr || mute || speed == 0) {
			continue;
		}
		queued = SDL_GetAudioStreamQueued(sound) / (int)sizeof(samples[0]);
		if (queued == 0) {
			SDL_PutAudioStreamData(sound, silence, sizeof(silence));
		}
		if (queued < SOUND_MAX * SDL_max(speed, 1.)) {
			SDL_PutAudioStreamData(sound, samples, (int)(count * sizeof(samples[0])));
		}
	}
}

void Gui::loop()
{
	Uint64 last = SDL_GetTicksNS(), drawn = 0;
	double due = 0; /* cycles to be done */

	while (events(), !quit) {
		Uint64 now = SDL_GetTicksNS();
		Uint64 lag = SDL_min(now - last, MAX_LAG_NS);
		Uint64 deadline = now + 15 * SDL_NS_PER_MS;
		bool running = session.hasRom && !session.paused;

		last = now;
		if (now - measureTime >= SDL_NS_PER_SECOND) {
			measured = (double)(m->cpu.cycles - measureCycles) / MACHINE_HZ / ((double)(now - measureTime) / SDL_NS_PER_SECOND);
			measureTime = now;
			measureCycles = m->cpu.cycles;
		}

		if (!running) {
			due = 0;
			if (!options->poll(m)) {
				return;
			}
		}
		else {
			due += (double)lag * speed * MACHINE_HZ / SDL_NS_PER_SECOND;
		}

		while (running && (speed == 0 || due >= SLICE)) {
			bool stopped = debug_run(session.d, SLICE);

			due -= SLICE;
			if (!options->poll(m)) {
				return;
			}
			if (stopped) {
				session.stopped();
				if (!visible) {
					show(true);
				}
				running = false;
			}
			if (SDL_GetTicksNS() >= deadline) {
				/* The host is too slow, don't let the window freeze */
				due = 0;
				break;
			}
		}
		play();

		updateTitle();
		drawMonitor();
		if (visible && now - drawn >= 12 * SDL_NS_PER_MS) {
			drawn = now;
			drawDebugger();
		}

		/* Presentation doesn't wait if e.g. the window is hidden */
		now = SDL_GetTicksNS() - now;
		if ((speed != 0 || !running) && now < 5 * SDL_NS_PER_MS) {
			SDL_DelayNS(5 * SDL_NS_PER_MS - now);
		}
	}
}

extern "C" bool gui_run(struct debug *debug, const struct gui_options *options)
{
	auto gui = std::make_unique<Gui>(debug, options);
	bool ok = gui->open();

	if (ok) {
		gui->loop();
	}
	else {
		fprintf(stderr, "Can't open the window: %s\n", SDL_GetError());
	}
	gui->close();

	return ok;
}
