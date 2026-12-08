#include <obs-module.h>
#include <graphics/graphics.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("conexao-smart-meter", "pt-BR")

namespace {
struct Meter {
    obs_source_t *source = nullptr;
    std::string port = "COM3";
    int baud = 115200;
    std::string mode = "auto";
    HANDLE serial = INVALID_HANDLE_VALUE;
    std::thread worker;
    std::atomic<bool> running{false};
    std::mutex mutex;
    std::string value = "OPEN";
    std::string scale;
    bool active = false;
    gs_texture_t *texture = nullptr;
    static constexpr uint32_t width = 900;
    static constexpr uint32_t height = 180;
};

std::wstring utf8_to_wide(const std::string &text)
{
    if (text.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (count <= 1) return {};
    std::wstring result(static_cast<size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, result.data(), count);
    result.resize(static_cast<size_t>(count - 1));
    return result;
}

void set_value(Meter *m, const std::string &value, const std::string &scale, bool active)
{
    std::lock_guard<std::mutex> guard(m->mutex);
    m->value = value;
    m->scale = scale;
    m->active = active;
}

bool parse_number(const std::string &s, double &out)
{
    try {
        size_t used = 0;
        out = std::stod(s, &used);
        return used == s.size();
    } catch (...) { return false; }
}

bool parse_packet(Meter *m, const std::string &raw)
{
    std::string line = raw;
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (line.size() < 4 || line[2] != '\'') return false;

    const std::string prefix = line.substr(0, 2);
    std::istringstream input(line.substr(3));
    std::vector<std::string> tokens;
    std::string token;
    while (input >> token) tokens.push_back(token);

    double a = 0.0, b = 0.0, c = 0.0;
    std::ostringstream out;
    out << std::fixed << std::setprecision(3);

    if (prefix == "qc" && tokens.size() >= 2 && (m->mode == "auto" || m->mode == "vi")) {
        if (!parse_number(tokens[0], a) || !parse_number(tokens[1], b)) return false;
        out << b << " V   " << a << " A";
        set_value(m, out.str(), "V⎓   A⎓", true);
        return true;
    }
    if (prefix == "dv" && !tokens.empty() && (m->mode == "auto" || m->mode == "volt")) {
        if (!parse_number(tokens[0], a)) return false;
        out << a << " V";
        set_value(m, out.str(), "V⎓ / V~", true);
        return true;
    }
    if (prefix == "zd" && (tokens.size() == 1 || tokens.size() == 7) && (m->mode == "auto" || m->mode == "diode")) {
        if (!parse_number(tokens[0], a)) return false;
        out << a << " V";
        set_value(m, out.str(), "▷|  DIODO", true);
        return true;
    }
    if (prefix == "db" && (tokens.size() == 3 || tokens.size() == 4 || tokens.size() == 6) && (m->mode == "auto" || m->mode == "power")) {
        if (!parse_number(tokens[0], a) || !parse_number(tokens[1], b) || !parse_number(tokens[2], c)) return false;
        out << b << " V   " << a << " A   " << c << " W";
        set_value(m, out.str(), "V⎓   A⎓   W", true);
        return true;
    }
    return false;
}

bool send_mode_command(Meter *m)
{
    const char *command = nullptr;
    if (m->mode == "vi") command = "setC\r\n";
    else if (m->mode == "diode") command = "setD\r\n";
    else if (m->mode == "volt") command = "setV\r\n";
    else if (m->mode == "power") command = "setB\r\n";
    else return true; // "auto" keeps the meter's current mode.

    DWORD written = 0;
    return WriteFile(m->serial, command, static_cast<DWORD>(std::strlen(command)),
                     &written, nullptr) && written == std::strlen(command);
}

DWORD baud_constant(int baud)
{
    switch (baud) {
    case 9600: return CBR_9600;
    case 19200: return CBR_19200;
    case 38400: return CBR_38400;
    case 57600: return CBR_57600;
    case 230400: return 230400;
    default: return CBR_115200;
    }
}

void serial_worker(Meter *m)
{
    std::string pending;
    char buffer[256];
    while (m->running.load()) {
        DWORD received = 0;
        if (!ReadFile(m->serial, buffer, sizeof(buffer), &received, nullptr)) break;
        for (DWORD i = 0; i < received; ++i) {
            if (buffer[i] == '\n') {
                parse_packet(m, pending);
                pending.clear();
            } else if (pending.size() < 256) {
                pending.push_back(buffer[i]);
            } else {
                pending.clear();
            }
        }
    }
    if (m->running.load()) set_value(m, "OPEN", "", false);
}

bool open_serial(Meter *m)
{
    std::string device = m->port;
    if (device.rfind("\\\\.\\", 0) != 0) device = "\\\\.\\" + device;
    const std::wstring wide_device = utf8_to_wide(device);
    m->serial = CreateFileW(wide_device.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (m->serial == INVALID_HANDLE_VALUE) return false;

    DCB config{};
    config.DCBlength = sizeof(config);
    if (!GetCommState(m->serial, &config)) { CloseHandle(m->serial); m->serial = INVALID_HANDLE_VALUE; return false; }
    config.BaudRate = baud_constant(m->baud);
    config.ByteSize = 8;
    config.Parity = NOPARITY;
    config.StopBits = ONESTOPBIT;
    if (!SetCommState(m->serial, &config)) { CloseHandle(m->serial); m->serial = INVALID_HANDLE_VALUE; return false; }

    COMMTIMEOUTS timeouts{};
    timeouts.ReadIntervalTimeout = 50;
    timeouts.ReadTotalTimeoutConstant = 100;
    timeouts.ReadTotalTimeoutMultiplier = 10;
    SetCommTimeouts(m->serial, &timeouts);

    // Select the requested JTX A9 measurement mode before reading packets.
    if (!send_mode_command(m)) {
        CloseHandle(m->serial);
        m->serial = INVALID_HANDLE_VALUE;
        return false;
    }

    m->running = true;
    m->worker = std::thread(serial_worker, m);
    return true;
}

void stop_serial(Meter *m)
{
    if (!m) return;

    // ReadFile uses finite timeouts, so the worker can leave its loop safely.
    m->running = false;

    if (m->serial != INVALID_HANDLE_VALUE)
        CancelIoEx(m->serial, nullptr);

    if (m->worker.joinable())
        m->worker.join();

    if (m->serial != INVALID_HANDLE_VALUE) {
        CloseHandle(m->serial);
        m->serial = INVALID_HANDLE_VALUE;
    }
}

void *source_create(obs_data_t *settings, obs_source_t *source)
{
    auto *m = new Meter();
    m->source = source;
    const char *port = obs_data_get_string(settings, "port");
    const char *mode = obs_data_get_string(settings, "mode");
    if (port && *port) m->port = port;
    if (mode && *mode) m->mode = mode;
    const int64_t baud = obs_data_get_int(settings, "baud");
    if (baud > 0) m->baud = static_cast<int>(baud);
    if (!open_serial(m)) set_value(m, "OPEN", "", false);
    return m;
}

void source_destroy(void *data)
{
    auto *m = static_cast<Meter *>(data);
    if (!m) return;
    stop_serial(m);
    if (m->texture) gs_texture_destroy(m->texture);
    delete m;
}

void source_update(void *data, obs_data_t *settings)
{
    auto *m = static_cast<Meter *>(data);
    stop_serial(m);
    const char *port = obs_data_get_string(settings, "port");
    const char *mode = obs_data_get_string(settings, "mode");
    m->port = (port && *port) ? port : "COM3";
    m->mode = (mode && *mode) ? mode : "auto";
    const int64_t baud = obs_data_get_int(settings, "baud");
    m->baud = baud > 0 ? static_cast<int>(baud) : 115200;
    set_value(m, "OPEN", "", false);
    open_serial(m);
}

void source_defaults(obs_data_t *settings)
{
    obs_data_set_default_string(settings, "port", "COM3");
    obs_data_set_default_int(settings, "baud", 115200);
    obs_data_set_default_string(settings, "mode", "auto");
}

// Lista as portas COM existentes no Windows usando QueryDosDevice.
void populate_serial_ports(obs_properties_t *props, const char *current_port)
{
    obs_property_t *port_prop = obs_properties_get(props, "port");
    if (!port_prop)
        return;

    obs_property_list_clear(port_prop);
    bool current_found = false;

    for (unsigned int number = 1; number <= 256; ++number) {
        const std::string port_name = "COM" + std::to_string(number);
        const std::wstring wide_name(port_name.begin(), port_name.end());
        wchar_t target[512]{};
        if (QueryDosDeviceW(wide_name.c_str(), target, static_cast<DWORD>(std::size(target))) != 0) {
            obs_property_list_add_string(port_prop, port_name.c_str(), port_name.c_str());
            if (current_port && port_name == current_port)
                current_found = true;
        }
    }

    // Mantém selecionável a porta salva, mesmo se o aparelho estiver desconectado.
    if (current_port && *current_port && !current_found)
        obs_property_list_add_string(port_prop, current_port, current_port);

    if (obs_property_list_item_count(port_prop) == 0)
        obs_property_list_add_string(port_prop, "Nenhuma porta COM detectada", "COM3");

    if (current_port && *current_port)
        obs_property_list_item_set_string(port_prop, 0, current_port);
}

bool refresh_serial_ports(obs_properties_t *props, obs_property_t *, void *data)
{
    auto *m = static_cast<Meter *>(data);
    populate_serial_ports(props, m ? m->port.c_str() : nullptr);
    return true;
}

obs_properties_t *source_properties(void *data)
{
    auto *m = static_cast<Meter *>(data);
    obs_properties_t *props = obs_properties_create();
    obs_properties_add_list(props, "port", "Porta serial", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
    populate_serial_ports(props, m ? m->port.c_str() : "COM3");
    obs_properties_add_button(props, "refresh_ports", "Atualizar portas", refresh_serial_ports);
    obs_property_t *baud = obs_properties_add_list(props, "baud", "Velocidade", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(baud, "115200", 115200);
    obs_property_list_add_int(baud, "9600", 9600);
    obs_property_list_add_int(baud, "230400", 230400);
    obs_property_t *mode = obs_properties_add_list(props, "mode", "Escala", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
    obs_property_list_add_string(mode, "Automático", "auto");
    obs_property_list_add_string(mode, "Tensão", "volt");
    obs_property_list_add_string(mode, "Diodo", "diode");
    obs_property_list_add_string(mode, "Tensão + corrente", "vi");
    obs_property_list_add_string(mode, "Potência", "power");
    return props;
}

void source_render(void *data, gs_effect_t *)
{
    auto *m = static_cast<Meter *>(data);
    if (!m) return;
    std::string value, scale;
    bool active = false;
    {
        std::lock_guard<std::mutex> guard(m->mutex);
        value = m->value;
        scale = m->scale;
        active = m->active;
    }

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(Meter::width);
    info.bmiHeader.biHeight = -static_cast<LONG>(Meter::height);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return;
    void *dib_bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &dib_bits, nullptr, 0);
    if (!bitmap || !dib_bits) { DeleteDC(dc); return; }
    HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
    std::memset(dib_bits, 0, Meter::width * Meter::height * 4);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, active ? RGB(255, 55, 55) : RGB(40, 235, 105));

    HFONT main_font = CreateFontW(58, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                  DEFAULT_PITCH, L"Arial");
    HGDIOBJ old_font = SelectObject(dc, main_font);
    const std::wstring wvalue = utf8_to_wide(value);
    TextOutW(dc, 12, 12, wvalue.c_str(), static_cast<int>(wvalue.size()));
    SelectObject(dc, old_font);
    DeleteObject(main_font);

    HFONT scale_font = CreateFontW(25, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                   DEFAULT_PITCH, L"Arial");
    old_font = SelectObject(dc, scale_font);
    const std::wstring wscale = utf8_to_wide(scale);
    TextOutW(dc, 14, 105, wscale.c_str(), static_cast<int>(wscale.size()));
    SelectObject(dc, old_font);
    DeleteObject(scale_font);
    GdiFlush();

    const auto *source_pixels = static_cast<const uint8_t *>(dib_bits);
    std::vector<uint8_t> pixels(Meter::width * Meter::height * 4);
    for (size_t i = 0; i < static_cast<size_t>(Meter::width) * Meter::height; ++i) {
        const uint8_t blue = source_pixels[i * 4];
        const uint8_t green = source_pixels[i * 4 + 1];
        const uint8_t red = source_pixels[i * 4 + 2];
        pixels[i * 4] = blue;
        pixels[i * 4 + 1] = green;
        pixels[i * 4 + 2] = red;
        pixels[i * 4 + 3] = std::max({blue, green, red});
    }

    SelectObject(dc, old_bitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);

    if (m->texture) { gs_texture_destroy(m->texture); m->texture = nullptr; }
    const uint8_t *planes[1] = { pixels.data() };
    m->texture = gs_texture_create(Meter::width, Meter::height, GS_BGRA, 1, planes, GS_DYNAMIC);
    if (m->texture) {
        gs_effect_t *effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
        while (gs_effect_loop(effect, "Draw")) gs_draw_sprite(m->texture, 0, Meter::width, Meter::height);
    }
}

uint32_t source_width(void *) { return Meter::width; }
uint32_t source_height(void *) { return Meter::height; }
const char *source_name(void *) { return "Conexão Smart Meter (JTX A9)"; }
} // namespace

bool obs_module_load(void)
{
    static obs_source_info info{};
    info.id = "conexao_smart_meter_source";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO;
    info.get_name = source_name;
    info.create = source_create;
    info.destroy = source_destroy;
    info.update = source_update;
    info.get_defaults = source_defaults;
    info.get_properties = source_properties;
    info.video_render = source_render;
    info.get_width = source_width;
    info.get_height = source_height;
    obs_register_source(&info);
    return true;
}
