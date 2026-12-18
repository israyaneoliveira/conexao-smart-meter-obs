#include <obs-module.h>
#include <graphics/graphics.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <cctype>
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
    static constexpr uint32_t width = 1920;
    static constexpr uint32_t height = 260;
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

    // O JTX A9 informa o modo ativo pelo prefixo do pacote. Em modo
    // automático, aceitamos a mudança de prefixo imediatamente, sem exigir
    // recriar/atualizar a fonte no OBS.
    std::string payload = line.substr(3);
    std::string upper_payload = payload;
    std::transform(upper_payload.begin(), upper_payload.end(), upper_payload.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });

    double a = 0.0, b = 0.0, c = 0.0;
    std::ostringstream out;
    out << std::fixed << std::setprecision(3);

    // Alguns firmwares enviam o estado aberto como texto (OPEN, OL ou O.L.),
    // em vez de uma leitura numérica. Verificamos o payload inteiro para não
    // depender da posição do campo no pacote zd.
    std::string normalized_payload = upper_payload;
    normalized_payload.erase(std::remove_if(normalized_payload.begin(), normalized_payload.end(),
        [](unsigned char ch) { return ch == '.' || ch == '-' || ch == '_' || ch == ' '; }),
        normalized_payload.end());
    if (prefix == "zd" && (normalized_payload.find("OPEN") != std::string::npos ||
                            normalized_payload.find("OVERLOAD") != std::string::npos ||
                            normalized_payload.find("OL") != std::string::npos)) {
        set_value(m, "OPEN", "DIODE", false);
        return true;
    }

    if (prefix == "qc" && tokens.size() >= 2) {
        if (!parse_number(tokens[0], a) || !parse_number(tokens[1], b)) return false;
        out << b << " V   " << a << " A";
        set_value(m, out.str(), "VI", true);
        return true;
    }
    if (prefix == "dv" && !tokens.empty()) {
        if (!parse_number(tokens[0], a)) return false;

        // JTX A9: 3.272 V e o valor de repouso em diodo (pontas abertas).
        // Exibe OPEN sem alterar as demais leituras numericas.
        if (std::fabs(a - 3.272) < 0.0005) {
            set_value(m, "OPEN", "DIODE", false);
            return true;
        }

        out << a << " V";
        set_value(m, out.str(), "VOLT", true);
        return true;
    }
    if (prefix == "zd" && (tokens.size() == 1 || tokens.size() == 7)) {
        if (!parse_number(tokens[0], a)) return false;
        // Faixa de repouso informada para o JTX A9 na escala de diodo.
        if (a >= 3.15 && a <= 3.35) {
            set_value(m, "OPEN", "DIODE", false);
            return true;
        }
        out << a << " V";
        set_value(m, out.str(), "DIODE", true);
        return true;
    }
    if (prefix == "db" && (tokens.size() == 3 || tokens.size() == 4 || tokens.size() == 6)) {
        if (!parse_number(tokens[0], a) || !parse_number(tokens[1], b) || !parse_number(tokens[2], c)) return false;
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
    SetLastError(ERROR_SUCCESS);
    m->serial = CreateFileW(wide_device.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (m->serial == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        blog(LOG_ERROR, "[Conexao Smart Meter] CreateFileW(%s) falhou. Erro Windows %lu%s",
             m->port.c_str(), error,
             error == ERROR_ACCESS_DENIED ? " (ACESSO NEGADO: a porta pode estar aberta por outro programa ou outra instancia do plugin)" :
             error == ERROR_FILE_NOT_FOUND ? " (PORTA NAO ENCONTRADA: confira o numero COM no Gerenciador de Dispositivos)" : "");
        return false;
    }

    DCB config{};
    config.DCBlength = sizeof(config);
    if (!GetCommState(m->serial, &config)) {
        const DWORD error = GetLastError();
        blog(LOG_ERROR, "[Conexao Smart Meter] GetCommState(%s) falhou. Erro Windows %lu.", m->port.c_str(), error);
        CloseHandle(m->serial); m->serial = INVALID_HANDLE_VALUE; return false;
    }
    config.BaudRate = baud_constant(m->baud);
    config.ByteSize = 8;
    config.Parity = NOPARITY;
    config.StopBits = ONESTOPBIT;
    if (!SetCommState(m->serial, &config)) {
        const DWORD error = GetLastError();
        blog(LOG_ERROR, "[Conexao Smart Meter] SetCommState(%s) falhou. Erro Windows %lu.", m->port.c_str(), error);
        CloseHandle(m->serial); m->serial = INVALID_HANDLE_VALUE; return false;
    }

    COMMTIMEOUTS timeouts{};
    timeouts.ReadIntervalTimeout = 50;
    timeouts.ReadTotalTimeoutConstant = 100;
    timeouts.ReadTotalTimeoutMultiplier = 10;
    if (!SetCommTimeouts(m->serial, &timeouts)) {
        const DWORD error = GetLastError();
        blog(LOG_ERROR, "[Conexao Smart Meter] SetCommTimeouts(%s) falhou. Erro Windows %lu.", m->port.c_str(), error);
        CloseHandle(m->serial); m->serial = INVALID_HANDLE_VALUE; return false;
    }

    // Select the requested JTX A9 measurement mode before reading packets.
    if (!send_mode_command(m)) {
        const DWORD error = GetLastError();
        blog(LOG_ERROR, "[Conexao Smart Meter] Falha ao enviar comando de modo para %s. Erro Windows %lu.", m->port.c_str(), error);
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
        blog(LOG_ERROR, "[Conexao Smart Meter] Fonte iniciada sem comunicacao serial em %s. Consulte as mensagens anteriores para o erro exato.", m->port.c_str());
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
                    COLORREF color, const wchar_t *font_name = L"Bahnschrift", bool bold = false)
{
    if (text.empty()) return;
    HFONT font = CreateFontW(height, 0, 0, 0, bold ? FW_BOLD : FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH, font_name);
    // Fallback presente nas instalações padrão do Windows caso Bahnschrift
    // não esteja disponível ou não possa ser carregada pelo GDI.
    if (!font) {
        font = CreateFontW(height, 0, 0, 0, bold ? FW_BOLD : FW_SEMIBOLD, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Bahnschrift");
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


void draw_neon_centered(HDC dc, const std::wstring &text, int center_x, int y,
                        int height, COLORREF color,
                        const wchar_t *font_name = L"Bahnschrift", bool bold = true)
{
    if (text.empty()) return;
    HFONT font = CreateFontW(height, 0, 0, 0, bold ? FW_BOLD : FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH, font_name);
    if (!font) return;
    HGDIOBJ old_font = SelectObject(dc, font);
    SIZE extent{};
    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &extent);
    SelectObject(dc, old_font);
    DeleteObject(font);
    draw_neon_text(dc, text, center_x - extent.cx / 2, y, height, color, font_name, bold);
}

void draw_panel_background(HDC dc)
{
    const COLORREF fill = RGB(22, 22, 24);       // ~9% opacity after alpha conversion
    const COLORREF outline = RGB(90, 95, 100);
    HPEN pen = CreatePen(PS_SOLID, 2, outline);
    HBRUSH brush = CreateSolidBrush(fill);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    HGDIOBJ old_brush = SelectObject(dc, brush);
    RoundRect(dc, 8, 8, static_cast<int>(Meter::width) - 8,
              static_cast<int>(Meter::height) - 8, 58, 58);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(brush);
    DeleteObject(pen);

    // Divisórias verdes entre as três escalas.
    HPEN divider = CreatePen(PS_SOLID, 3, RGB(35, 255, 35));
    old_pen = SelectObject(dc, divider);
    MoveToEx(dc, 640, 34, nullptr); LineTo(dc, 640, 226);
    MoveToEx(dc, 1280, 34, nullptr); LineTo(dc, 1280, 226);
    SelectObject(dc, old_pen);
    DeleteObject(divider);
}

void draw_diode_symbol(HDC dc, int cx, int cy, COLORREF color)
{
    // Simbolo reduzido para ficar proporcional ao texto OPEN e aos demais icones.
    HPEN pen = CreatePen(PS_SOLID, 4, color);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    HBRUSH brush = CreateSolidBrush(color);
    HGDIOBJ old_brush = SelectObject(dc, brush);
    MoveToEx(dc, cx - 82, cy, nullptr);
    LineTo(dc, cx - 35, cy);
    POINT triangle[3] = {{cx - 35, cy - 36}, {cx + 25, cy}, {cx - 35, cy + 36}};
    Polygon(dc, triangle, 3);
    MoveToEx(dc, cx + 31, cy - 42, nullptr);
    LineTo(dc, cx + 31, cy + 42);
    MoveToEx(dc, cx + 31, cy, nullptr);
    LineTo(dc, cx + 82, cy);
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

    const COLORREF white = RGB(245, 247, 250);
    const COLORREF green = RGB(35, 255, 35);
    const COLORREF yellow = RGB(255, 220, 20);
    const COLORREF red = RGB(255, 35, 42);
    const COLORREF muted = RGB(95, 105, 110);

    // Painel A9 compacto: três áreas fixas, sem logo e sem símbolos decorativos.
    draw_panel_background(dc);

    // Títulos das três escalas.
    draw_neon_centered(dc, L"DIODO", 320, 38, 48, white);
    draw_neon_centered(dc, L"TENSÃO", 960, 38, 48, white);
    draw_neon_centered(dc, L"TENSÃO + AMPERAGEM", 1600, 38, 48, white, L"Bahnschrift", true);

    // Diodo: traços verdes em standby; leitura normal durante a medição.
    std::wstring diode_value = L"-----";
    COLORREF diode_color = green;
    if (scale == "DIODE" && active) {
        diode_value = utf8_to_wide(value);
        diode_color = green;
    }
    draw_neon_centered(dc, diode_value, 320, 105, 92, diode_color);

    // Tensão: preenchida somente quando esta for a escala ativa.
    std::wstring voltage_value = L"----- V";
    const COLORREF voltage_idle_blue = RGB(65, 150, 255);
    COLORREF voltage_color = voltage_idle_blue;
    if (scale == "VOLT") {
        voltage_value = utf8_to_wide(value);
        voltage_color = yellow;
    }
    draw_neon_centered(dc, voltage_value, 960, 112, 78, voltage_color);

    // Tensão + corrente: exibe V e A lado a lado, sem o campo de watts.
    std::wstring power_voltage = L"----- V";
    std::wstring power_current = L"----- A";
    if (scale == "VI" || scale == "POWER") {
        std::istringstream values(value);
        std::string volts, vunit, amps, aunit;
        values >> volts >> vunit >> amps >> aunit;
        if (!volts.empty() && !amps.empty()) {
            power_voltage = utf8_to_wide(volts + " " + vunit);
            power_current = utf8_to_wide(amps + " " + aunit);
        }
    }
    draw_neon_centered(dc, power_voltage, 1450, 112, 66, yellow);
    draw_neon_centered(dc, L"/", 1600, 112, 66, white);
    draw_neon_centered(dc, power_current, 1750, 112, 66, red);

    GdiFlush();

    const auto *source_pixels = static_cast<const uint8_t *>(dib_bits);
    std::vector<uint8_t> pixels(static_cast<size_t>(Meter::width) * Meter::height * 4);
    for (size_t i = 0; i < static_cast<size_t>(Meter::width) * Meter::height; ++i) {
        const uint8_t blue = source_pixels[i * 4];
        const uint8_t green_channel = source_pixels[i * 4 + 1];
        const uint8_t red_channel = source_pixels[i * 4 + 2];
        pixels[i * 4] = blue;
        pixels[i * 4 + 1] = green_channel;
        pixels[i * 4 + 2] = red_channel;
        // Alpha proporcional ao brilho: painel fumê ~9%, textos e linhas nítidos.
        pixels[i * 4 + 3] = std::max({blue, green_channel, red_channel});
    }

    SelectObject(dc, old_bitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);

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
    blog(LOG_INFO, "[Conexao Smart Meter] Layout por modo; repouso numerico de diodo (~3,2 V) mascarado como OPEN");
    return true;
}
