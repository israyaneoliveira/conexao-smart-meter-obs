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
#include <cctype>
#include <cmath>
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
    // Alguns adaptadores/firmwares variam entre CR, LF, CRLF e espaços.
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' ||
                              line.back() == ' ' || line.back() == '\t' || line.back() == '\0'))
        line.pop_back();
    size_t first = line.find_first_not_of(" \t\0");
    if (first == std::string::npos) return false;
    line.erase(0, first);
    if (line.size() < 2) return false;

    std::string prefix = line.substr(0, 2);
    std::transform(prefix.begin(), prefix.end(), prefix.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (prefix != "qc" && prefix != "dv" && prefix != "zd" && prefix != "db")
        return false;

    // O protocolo normalmente usa qc'/dv'/zd'/db', mas alguns firmwares
    // entregam ':' ou espaço como separador. Aceitamos essas variantes.
    size_t payload_pos = 2;
    if (payload_pos < line.size() && (line[payload_pos] == '\'' || line[payload_pos] == ':' ||
        line[payload_pos] == '=' || line[payload_pos] == ','))
        ++payload_pos;
    while (payload_pos < line.size() && (line[payload_pos] == ' ' || line[payload_pos] == '\t'))
        ++payload_pos;
    std::string payload = line.substr(payload_pos);
    if (payload.empty()) return false;

    std::string upper_payload = payload;
    std::transform(upper_payload.begin(), upper_payload.end(), upper_payload.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
    std::string normalized_payload = upper_payload;
    normalized_payload.erase(std::remove_if(normalized_payload.begin(), normalized_payload.end(),
        [](unsigned char ch) { return ch == '.' || ch == '-' || ch == '_' ||
                                      ch == ' ' || ch == '\t'; }), normalized_payload.end());
    if (prefix == "zd" && (normalized_payload.find("OPEN") != std::string::npos ||
                            normalized_payload.find("OVERLOAD") != std::string::npos ||
                            normalized_payload == "OL" || normalized_payload == "O.L.")) {
        set_value(m, "OPEN", "DIODE", false);
        return true;
    }

    std::istringstream input(payload);
    std::vector<std::string> tokens;
    std::string token;
    while (input >> token) tokens.push_back(token);
    // Compatibilidade com firmware que separa campos por vírgula.
    if (tokens.size() == 1 && payload.find(',') != std::string::npos) {
        tokens.clear();
        std::stringstream csv(payload);
        while (std::getline(csv, token, ',')) {
            size_t a = token.find_first_not_of(" \t");
            size_t b = token.find_last_not_of(" \t");
            if (a != std::string::npos) tokens.push_back(token.substr(a, b - a + 1));
        }
    }

    auto number = [](std::string value, double &out) {
        // Decimal brasileiro em pacotes separados por ponto e vírgula.
        if (value.find(',') != std::string::npos && value.find('.') == std::string::npos)
            std::replace(value.begin(), value.end(), ',', '.');
        return parse_number(value, out);
    };

    double a = 0.0, b = 0.0, c = 0.0;
    std::ostringstream out;
    out << std::fixed << std::setprecision(3);

    if (prefix == "qc" && tokens.size() >= 2) {
        if (!number(tokens[0], a) || !number(tokens[1], b)) return false;
        out << b << " V   " << a << " A";
        set_value(m, out.str(), "VI", true);
        return true;
    }
    if (prefix == "dv" && !tokens.empty()) {
        if (!number(tokens[0], a)) return false;
        out << a << " V";
        set_value(m, out.str(), "VOLT", true);
        return true;
    }
    if (prefix == "zd" && !tokens.empty()) {
        if (!number(tokens[0], a)) return false;
        // O repouso do A9 é exatamente 3.272 V: só esse valor vira OPEN.
        if (std::fabs(a - 3.272) < 0.0005) {
            set_value(m, "OPEN", "DIODE", false);
            return true;
        }
        out << a << " V";
        set_value(m, out.str(), "DIODE", true);
        return true;
    }
    if (prefix == "db" && (tokens.size() == 3 || tokens.size() == 4 || tokens.size() == 6)) {
        if (!number(tokens[0], a) || !number(tokens[1], b) || !number(tokens[2], c)) return false;
        out << b << " V   " << a << " A   " << c << " W";
        if (tokens.size() >= 6)
            out << "   " << tokens[3] << " mAh   " << tokens[4] << " mWh   " << tokens[5];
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
    while (m->running.load()) {
        DWORD received = 0;
        if (!ReadFile(m->serial, buffer, sizeof(buffer), &received, nullptr)) {
            if (m->running.load())
                blog(LOG_WARNING, "[Conexao Smart Meter] Erro de leitura serial (Windows %lu).", GetLastError());
            break;
        }
        for (DWORD i = 0; i < received; ++i) {
            const char ch = buffer[i];
            if (ch == '\r' || ch == '\n') {
                if (!pending.empty()) {
                    if (!parse_packet(m, pending) && pending.size() >= 2) {
                        // Diagnóstico útil no log do OBS, sem registrar cada byte.
                        blog(LOG_DEBUG, "[Conexao Smart Meter] Pacote serial não reconhecido: %s", pending.c_str());
                    }
                    pending.clear();
                }
            } else if (pending.size() < 256) {
                pending.push_back(ch);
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
    if (m->serial == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        blog(LOG_ERROR, "[Conexao Smart Meter] CreateFileW falhou na porta %s (erro Windows %lu)",
             m->port.c_str(), static_cast<unsigned long>(error));
        return false;
    }

    DCB config{};
    config.DCBlength = sizeof(config);
    if (!GetCommState(m->serial, &config)) {
        const DWORD error = GetLastError();
        blog(LOG_ERROR, "[Conexao Smart Meter] GetCommState falhou na porta %s (erro Windows %lu)",
             m->port.c_str(), static_cast<unsigned long>(error));
        CloseHandle(m->serial); m->serial = INVALID_HANDLE_VALUE; return false;
    }
    config.BaudRate = baud_constant(m->baud);
    config.ByteSize = 8;
    config.Parity = NOPARITY;
    config.StopBits = ONESTOPBIT;
    if (!SetCommState(m->serial, &config)) {
        const DWORD error = GetLastError();
        blog(LOG_ERROR, "[Conexao Smart Meter] SetCommState falhou na porta %s (erro Windows %lu)",
             m->port.c_str(), static_cast<unsigned long>(error));
        CloseHandle(m->serial); m->serial = INVALID_HANDLE_VALUE; return false;
    }

    COMMTIMEOUTS timeouts{};
    timeouts.ReadIntervalTimeout = 50;
    timeouts.ReadTotalTimeoutConstant = 100;
    timeouts.ReadTotalTimeoutMultiplier = 10;
    // Preserve o comportamento da DLL antiga: falha ao configurar timeouts
    // é registrada, mas não derruba uma porta que já foi aberta com sucesso.
    if (!SetCommTimeouts(m->serial, &timeouts)) {
        const DWORD error = GetLastError();
        blog(LOG_WARNING, "[Conexao Smart Meter] SetCommTimeouts falhou na porta %s (erro Windows %lu); mantendo a conexão aberta",
             m->port.c_str(), static_cast<unsigned long>(error));
    }
    // Não chamar SetupComm/PurgeComm: essas operações não existiam na versão
    // que sincronizava com o JTX A9 e podem descartar dados do equipamento.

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
    if (!open_serial(m)) {
        set_value(m, "OPEN", "", false);
        blog(LOG_WARNING, "[Conexao Smart Meter] Nao foi possivel abrir %s. Confira a porta e se outro programa esta usando o multimetro.", m->port.c_str());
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
    open_serial(m);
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
    HFONT font = CreateFontW(height, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH, font_name);
    // Fallback presente nas instalações padrão do Windows caso Bahnschrift
    // não esteja disponível ou não possa ser carregada pelo GDI.
    if (!font) {
        font = CreateFontW(height, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI Semibold");
    }
    if (!font) return;
    HGDIOBJ old_font = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    const COLORREF halo = RGB(GetRValue(color) / 7, GetGValue(color) / 7, GetBValue(color) / 7);
    SetTextColor(dc, halo);
    for (int ox = -9; ox <= 9; ox += 3)
        for (int oy = -9; oy <= 9; oy += 3)
            TextOutW(dc, x + ox, y + oy, text.c_str(), static_cast<int>(text.size()));
    const COLORREF mid = RGB(GetRValue(color) * 3 / 5, GetGValue(color) * 3 / 5, GetBValue(color) * 3 / 5);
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
    std::memset(dib_bits, 0, static_cast<size_t>(Meter::width) * Meter::height * 4);
    const COLORREF neon = active ? RGB(255, 38, 48) : RGB(35, 255, 105);

    if (!active) {
        draw_neon_text(dc, L"OPEN", 18, 36, 92, neon);
    } else if (scale == "DIODE") {
        draw_diode_symbol(dc, 450, 52, neon);
        draw_neon_text(dc, utf8_to_wide(value), 255, 118, 48, neon);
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
        std::string mah, mahunit, mwh, mwhunit, elapsed;
        values >> volts >> vunit >> amps >> aunit >> watts >> wunit;
        values >> mah >> mahunit >> mwh >> mwhunit >> elapsed;
        draw_neon_text(dc, L"V⎓", 18, 2, 25, neon);
        draw_neon_text(dc, utf8_to_wide(volts + " " + vunit), 18, 32, 39, neon);
        draw_neon_text(dc, L"A⎓", 310, 2, 25, neon);
        draw_neon_text(dc, utf8_to_wide(amps + " " + aunit), 310, 32, 39, neon);
        draw_neon_text(dc, L"W", 625, 2, 25, neon);
        draw_neon_text(dc, utf8_to_wide(watts + " " + wunit), 625, 32, 39, neon);
        if (!mah.empty()) {
            draw_neon_text(dc, utf8_to_wide(mah + " " + mahunit), 18, 105, 25, neon);
            draw_neon_text(dc, utf8_to_wide(mwh + " " + mwhunit), 300, 105, 25, neon);
            draw_neon_text(dc, utf8_to_wide(elapsed), 620, 105, 25, neon);
        }
    } else {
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

    // This source uses OBS_SOURCE_CUSTOM_DRAW, so OBS passes a null effect.
    // Render through the base effect here, avoiding a nested obs_source_draw()
    // effect loop (the source of the reported "effect is already active" warning).
    if (!m->texture) {
        m->texture = gs_texture_create(Meter::width, Meter::height, GS_BGRA,
                                       1, nullptr, GS_DYNAMIC);
    }
    if (m->texture) {
        gs_texture_set_image(m->texture, pixels.data(), Meter::width * 4, false);
        gs_effect_t *draw_effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
        if (draw_effect) {
            gs_eparam_t *image = gs_effect_get_param_by_name(draw_effect, "image");
            if (image) gs_effect_set_texture(image, m->texture);
            while (gs_effect_loop(draw_effect, "Draw"))
                gs_draw_sprite(m->texture, 0, Meter::width, Meter::height);
        }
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
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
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
    blog(LOG_INFO, "[Conexao Smart Meter] Build 1.1.1 carregado; 3.272 V de repouso convertido para OPEN no diodo e neon Bahnschrift");
    return true;
}
