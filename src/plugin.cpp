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
    std::string port = "COM23";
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
    std::atomic<bool> render_logged{false};
    std::atomic<bool> texture_logged{false};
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
        set_value(m, out.str(), "VI", true);
        return true;
    }
    if (prefix == "dv" && !tokens.empty() && (m->mode == "auto" || m->mode == "volt")) {
        if (!parse_number(tokens[0], a)) return false;
        out << a << " V";
        set_value(m, out.str(), "VOLT", true);
        return true;
    }
    if (prefix == "zd" && (tokens.size() == 1 || tokens.size() == 7) && (m->mode == "auto" || m->mode == "diode")) {
        if (!parse_number(tokens[0], a)) return false;
        out << a << " V";
        set_value(m, out.str(), "DIODE", true);
        return true;
    }
    if (prefix == "db" && (tokens.size() == 3 || tokens.size() == 4 || tokens.size() == 6) && (m->mode == "auto" || m->mode == "power")) {
        if (!parse_number(tokens[0], a) || !parse_number(tokens[1], b) || !parse_number(tokens[2], c)) return false;
        out << b << " V   " << a << " A   " << c << " W";
        set_value(m, out.str(), "POWER", true);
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
    bool logged_first_packet = false;
    while (m->running.load()) {
        DWORD received = 0;
        if (!ReadFile(m->serial, buffer, sizeof(buffer), &received, nullptr)) {
            const DWORD error = GetLastError();
            if (m->running.load())
                blog(LOG_WARNING, "[ConexaoSmartMeter] Erro de leitura serial (Windows %lu).", error);
            break;
        }
        for (DWORD i = 0; i < received; ++i) {
            if (buffer[i] == '\n') {
                if (parse_packet(m, pending) && !logged_first_packet) {
                    blog(LOG_INFO, "[ConexaoSmartMeter] Primeiro pacote JTX A9 reconhecido na porta %s.", m->port.c_str());
                    logged_first_packet = true;
                }
                pending.clear();
            } else if (pending.size() < 256) {
                pending.push_back(buffer[i]);
            } else {
                pending.clear();
            }
        }
    }
    if (m->running.load()) set_value(m, "OPEN", "", false);
    blog(LOG_INFO, "[ConexaoSmartMeter] Leitura serial encerrada.");
}

bool open_serial(Meter *m)
{
    std::string device = m->port;
    if (device.rfind("\\\\.\\", 0) != 0) device = "\\\\.\\" + device;
    const std::wstring wide_device = utf8_to_wide(device);
    m->serial = CreateFileW(wide_device.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (m->serial == INVALID_HANDLE_VALUE) {
        blog(LOG_WARNING, "[ConexaoSmartMeter] Nao foi possivel abrir %s (erro Windows %lu).",
             device.c_str(), GetLastError());
        return false;
    }

    DCB config{};
    config.DCBlength = sizeof(config);
    if (!GetCommState(m->serial, &config)) {
        blog(LOG_WARNING, "[ConexaoSmartMeter] GetCommState falhou em %s (erro %lu).", device.c_str(), GetLastError());
        CloseHandle(m->serial); m->serial = INVALID_HANDLE_VALUE; return false;
    }
    config.BaudRate = baud_constant(m->baud);
    config.ByteSize = 8;
    config.Parity = NOPARITY;
    config.StopBits = ONESTOPBIT;
    if (!SetCommState(m->serial, &config)) {
        blog(LOG_WARNING, "[ConexaoSmartMeter] SetCommState falhou em %s (erro %lu).", device.c_str(), GetLastError());
        CloseHandle(m->serial); m->serial = INVALID_HANDLE_VALUE; return false;
    }

    COMMTIMEOUTS timeouts{};
    timeouts.ReadIntervalTimeout = 50;
    timeouts.ReadTotalTimeoutConstant = 100;
    timeouts.ReadTotalTimeoutMultiplier = 10;
    if (!SetCommTimeouts(m->serial, &timeouts)) {
        blog(LOG_WARNING, "[ConexaoSmartMeter] SetCommTimeouts falhou em %s (erro %lu).", device.c_str(), GetLastError());
        CloseHandle(m->serial);
        m->serial = INVALID_HANDLE_VALUE;
        return false;
    }
    // Discard stale bytes left in the driver's input/output queues.
    PurgeComm(m->serial, PURGE_RXCLEAR | PURGE_TXCLEAR);

    // Select the requested JTX A9 measurement mode before reading packets.
    if (!send_mode_command(m)) {
        blog(LOG_WARNING, "[ConexaoSmartMeter] Falha ao enviar comando de modo para %s (erro %lu).", device.c_str(), GetLastError());
        CloseHandle(m->serial);
        m->serial = INVALID_HANDLE_VALUE;
        return false;
    }

    blog(LOG_INFO, "[ConexaoSmartMeter] Porta %s aberta em %d baud; aguardando dados do JTX A9.", device.c_str(), m->baud);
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
    if (!open_serial(m)) {
        set_value(m, "OPEN", "", false);
        blog(LOG_WARNING, "[ConexaoSmartMeter] Nao conectou em %s. Confira a porta e se outro programa esta usando o multimetro.", m->port.c_str());
    }
    return m;
}

void source_destroy(void *data)
{
    auto *m = static_cast<Meter *>(data);
    if (!m) return;
    stop_serial(m);
    if (m->texture) {
        obs_enter_graphics();
        gs_texture_destroy(m->texture);
        obs_leave_graphics();
        m->texture = nullptr;
    }
    delete m;
}

void source_update(void *data, obs_data_t *settings)
{
    auto *m = static_cast<Meter *>(data);
    stop_serial(m);
    const char *port = obs_data_get_string(settings, "port");
    const char *mode = obs_data_get_string(settings, "mode");
    m->port = (port && *port) ? port : "COM23";
    m->mode = (mode && *mode) ? mode : "auto";
    const int64_t baud = obs_data_get_int(settings, "baud");
    m->baud = baud > 0 ? static_cast<int>(baud) : 115200;
    set_value(m, "OPEN", "", false);
    if (!open_serial(m))
        blog(LOG_WARNING, "[ConexaoSmartMeter] Nao conectou em %s apos atualizar as propriedades.", m->port.c_str());
}

void source_defaults(obs_data_t *settings)
{
    obs_data_set_default_string(settings, "port", "COM23");
    obs_data_set_default_int(settings, "baud", 115200);
    obs_data_set_default_string(settings, "mode", "auto");
}

obs_properties_t *source_properties(void *)
{
    obs_properties_t *props = obs_properties_create();
    obs_properties_add_text(props, "port", "Porta serial (ex.: COM23)", OBS_TEXT_DEFAULT);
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

void draw_neon_text(HDC dc, const std::wstring &text, int x, int y, int height,
                    COLORREF color, const wchar_t *font_name = L"Bahnschrift SemiBold")
{
    if (text.empty()) return;
    HFONT font = CreateFontW(height, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, DEFAULT_PITCH, font_name);
    HGDIOBJ old_font = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    // Soft outer halo, then a crisp bright core. Alpha is reconstructed from
    // the rendered RGB channels below, keeping the canvas fully transparent.
    const COLORREF halo = RGB(GetRValue(color) / 5, GetGValue(color) / 5, GetBValue(color) / 5);
    SetTextColor(dc, halo);
    for (int ox = -3; ox <= 3; ox += 3)
        for (int oy = -3; oy <= 3; oy += 3)
            TextOutW(dc, x + ox, y + oy, text.c_str(), static_cast<int>(text.size()));
    const COLORREF mid = RGB(GetRValue(color) / 2, GetGValue(color) / 2, GetBValue(color) / 2);
    SetTextColor(dc, mid);
    TextOutW(dc, x - 1, y, text.c_str(), static_cast<int>(text.size()));
    TextOutW(dc, x + 1, y, text.c_str(), static_cast<int>(text.size()));
    SetTextColor(dc, color);
    TextOutW(dc, x, y, text.c_str(), static_cast<int>(text.size()));
    SelectObject(dc, old_font);
    DeleteObject(font);
}

void draw_diode_symbol(HDC dc, int cx, int cy, COLORREF color)
{
    // Schematic diode symbol requested by the user: lead, filled triangle,
    // and a vertical cathode bar, without a panel or background.
    HPEN pen = CreatePen(PS_SOLID, 7, color);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    HBRUSH brush = CreateSolidBrush(color);
    HGDIOBJ old_brush = SelectObject(dc, brush);
    MoveToEx(dc, cx - 145, cy, nullptr);
    LineTo(dc, cx - 62, cy);
    POINT triangle[3] = {{cx - 62, cy - 62}, {cx + 42, cy}, {cx - 62, cy + 62}};
    Polygon(dc, triangle, 3);
    MoveToEx(dc, cx + 55, cy - 72, nullptr);
    LineTo(dc, cx + 55, cy + 72);
    MoveToEx(dc, cx + 55, cy, nullptr);
    LineTo(dc, cx + 145, cy);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(brush);
    DeleteObject(pen);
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
    const COLORREF neon = active ? RGB(255, 38, 48) : RGB(35, 255, 105);

    if (!active) {
        draw_neon_text(dc, L"OPEN", 18, 36, 92, neon);
    } else if (scale == "DIODE") {
        draw_diode_symbol(dc, 450, 48, neon);
        draw_neon_text(dc, utf8_to_wide(value), 255, 112, 56, neon);
    } else if (scale == "VI") {
        std::istringstream values(value);
        std::string volts, amps, vunit, aunit;
        values >> volts >> vunit >> amps >> aunit;
        draw_neon_text(dc, L"V⎓", 18, 4, 30, neon);
        draw_neon_text(dc, utf8_to_wide(volts + " " + vunit), 18, 42, 58, neon);
        draw_neon_text(dc, L"A⎓", 480, 4, 30, neon);
        draw_neon_text(dc, utf8_to_wide(amps + " " + aunit), 480, 42, 58, neon);
    } else if (scale == "POWER") {
        std::istringstream values(value);
        std::string volts, vunit, amps, aunit, watts, wunit;
        values >> volts >> vunit >> amps >> aunit >> watts >> wunit;
        draw_neon_text(dc, L"V⎓", 18, 2, 26, neon);
        draw_neon_text(dc, utf8_to_wide(volts + " " + vunit), 18, 35, 42, neon);
        draw_neon_text(dc, L"A⎓", 310, 2, 26, neon);
        draw_neon_text(dc, utf8_to_wide(amps + " " + aunit), 310, 35, 42, neon);
        draw_neon_text(dc, L"W", 625, 2, 26, neon);
        draw_neon_text(dc, utf8_to_wide(watts + " " + wunit), 625, 35, 42, neon);
    } else { // voltage-only mode
        draw_neon_text(dc, L"V⎓ / V~", 18, 4, 30, neon);
        draw_neon_text(dc, utf8_to_wide(value), 18, 48, 62, neon);
    }
    GdiFlush();

    const auto *source_pixels = static_cast<const uint8_t *>(dib_bits);
    std::vector<uint8_t> pixels(static_cast<size_t>(Meter::width) * Meter::height * 4);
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

    size_t nontransparent = 0;
    for (size_t i = 3; i < pixels.size(); i += 4) {
        if (pixels[i] != 0) ++nontransparent;
    }

    if (!m->render_logged.exchange(true)) {
        blog(LOG_INFO,
             "[ConexaoSmartMeter] Render chamado; modo=%s; estado=%s; pixels visiveis=%llu.",
             scale.empty() ? "OPEN" : scale.c_str(), active ? "medindo" : "aguardando",
             static_cast<unsigned long long>(nontransparent));
    }

    if (!m->texture) {
        m->texture = gs_texture_create(Meter::width, Meter::height, GS_BGRA,
                                       1, nullptr, GS_DYNAMIC);
        if (!m->texture) {
            blog(LOG_ERROR, "[ConexaoSmartMeter] Falha ao criar textura BGRA 900x180.");
        } else if (!m->texture_logged.exchange(true)) {
            blog(LOG_INFO, "[ConexaoSmartMeter] Textura BGRA 900x180 criada com sucesso.");
        }
    }
    if (m->texture) {
        gs_texture_set_image(m->texture, pixels.data(), Meter::width * 4, false);
        obs_source_draw(m->texture, 0, 0, Meter::width, Meter::height, false);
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
