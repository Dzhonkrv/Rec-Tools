// Dibujo con Direct2D (tarjeta gráfica) y animaciones por tiempo real.
#pragma once
#include "comun.h"
#include <d2d1.h>
#include <d2d1helper.h>
#include <dwrite.h>
#include <cmath>
#include <map>

struct PointF { float X = 0, Y = 0; PointF() {} PointF(float x, float y) : X(x), Y(y) {} };
struct RectF {
    float X = 0, Y = 0, Width = 0, Height = 0;
    RectF() {}
    RectF(float x, float y, float w, float h) : X(x), Y(y), Width(w), Height(h) {}
    float GetRight() const { return X + Width; }
    float GetBottom() const { return Y + Height; }
    RectF Crecer(float d) const { return RectF(X - d, Y - d, Width + 2 * d, Height + 2 * d); }
};
struct Color { float r, g, b, a; Color(int A, int R, int G, int B) : r(R / 255.f), g(G / 255.f), b(B / 255.f), a(A / 255.f) {} };

inline float Limitar(float v, float a = 0, float b = 1) { return v < a ? a : v > b ? b : v; }
inline Color Mezcla(Color a, const Color& b, float t) {
    t = Limitar(t);
    a.r += (b.r - a.r) * t; a.g += (b.g - a.g) * t; a.b += (b.b - a.b) * t; a.a += (b.a - a.a) * t;
    return a;
}
inline Color Alfa(Color c, float a) { c.a *= Limitar(a); return c; }
inline float SalidaSuave(float t) { t = 1 - Limitar(t); return 1 - t * t * t; }

extern bool gSinAnimaciones;   // respeta "Efectos de animación" de Windows

// Resorte: llega al destino con inercia, igual de rápido a 60 o a 240 Hz.
struct Resorte {
    float x = 0, v = 0, meta = 0, w = 28, z = 1;
    Resorte(float frecuencia = 28, float amortiguacion = 1) : w(frecuencia), z(amortiguacion) {}
    void Fijar(float a) { x = meta = a; v = 0; }
    bool Paso(float dt) {
        if (gSinAnimaciones) { Fijar(meta); return false; }
        if (x == meta && v == 0) return false;
        int n = std::max(1, (int)std::ceil(dt * 480));
        float h = dt / n;
        for (int i = 0; i < n; i++) { v += (w * w * (meta - x) - 2 * z * w * v) * h; x += v * h; }
        if (std::fabs(meta - x) < 0.002f && std::fabs(v) < 0.02f) { Fijar(meta); return false; }
        return true;
    }
};

class Lienzo {
public:
    float alfa = 1;            // transparencia del grupo que se está dibujando
    bool moviendo = false;     // con texto en movimiento no se ajusta a píxeles (evita saltos)

    bool Iniciar(HWND h) {
        hwnd = h;
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, (void**)fabrica.put()))) return false;
        return SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)letras.put()));
    }
    bool Empezar(const Color& fondo, float escala) {
        if (!rt) {
            RECT r; GetClientRect(hwnd, &r);
            if (FAILED(fabrica->CreateHwndRenderTarget(D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), 96, 96),
                    D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(r.right, r.bottom)), rt.put()))) return false;
            if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0), pincel.put()))) { rt.reset(); return false; }
        }
        rt->BeginDraw();
        base = D2D1::Matrix3x2F::Scale(escala, escala);
        Mover();
        rt->Clear(D2D1::ColorF(fondo.r, fondo.g, fondo.b));
        alfa = 1;
        return true;
    }
    void Terminar() {
        if (rt->EndDraw() == (HRESULT)D2DERR_RECREATE_TARGET) { pincel.reset(); rt.reset(); InvalidateRect(hwnd, nullptr, FALSE); }
    }
    // Desplaza, escala alrededor de un punto y gira lo que se dibuje después.
    void Mover(float dx = 0, float dy = 0, float esc = 1, PointF c = PointF(), float grados = 0) {
        rt->SetTransform(D2D1::Matrix3x2F::Rotation(grados, D2D1::Point2F(c.X, c.Y)) * D2D1::Matrix3x2F::Scale(esc, esc, D2D1::Point2F(c.X, c.Y)) *
                         D2D1::Matrix3x2F::Translation(dx, dy) * base);
    }
    void Relleno(const Color& c, const RectF& r, float rad) {
        if (r.Width <= 0 || r.Height <= 0) return;
        rad = std::min(rad, std::min(r.Width, r.Height) / 2);
        rt->FillRoundedRectangle(D2D1::RoundedRect(R(r), rad, rad), P(c));
    }
    void Borde(const Color& c, const RectF& r, float rad, float grueso) { rt->DrawRoundedRectangle(D2D1::RoundedRect(R(r), rad, rad), P(c), grueso); }
    void Circulo(const Color& c, float x, float y, float rad) { rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), rad, rad), P(c)); }
    void Aro(const Color& c, float x, float y, float rad, float grueso) { rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), rad, rad), P(c), grueso); }
    void Linea(const Color& c, float x1, float y1, float x2, float y2, float g) { rt->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), P(c), g, Redonda()); }
    void Arco(const Color& c, float x, float y, float rad, float ini, float largo, float g) {
        const int n = 20;
        for (int i = 0; i < n; i++) {
            float a = ini + largo * i / n, b = ini + largo * (i + 1) / n;
            Linea(c, x + rad * std::cos(a), y + rad * std::sin(a), x + rad * std::cos(b), y + rad * std::sin(b), g);
        }
    }
    // Sombra o resplandor suave alrededor de un rectángulo.
    void Resplandor(const Color& c, const RectF& r, float rad, float tam, float fuerza) {
        if (fuerza <= 0.004f) return;
        const int n = 10;
        for (int i = n; i >= 1; i--) { float d = tam * i / n; Relleno(Alfa(c, fuerza / n), r.Crecer(d), rad + d); }
    }
    void Degradado(const Color& a, const Color& b, const RectF& r, float rad) {
        D2D1_GRADIENT_STOP p[2] = {{0, F(a)}, {1, F(b)}};
        Com<ID2D1GradientStopCollection> col; Com<ID2D1LinearGradientBrush> br;
        if (FAILED(rt->CreateGradientStopCollection(p, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, col.put()))) return;
        if (FAILED(rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.X, 0), D2D1::Point2F(r.GetRight(), 0)), col, br.put()))) return;
        rt->FillRoundedRectangle(D2D1::RoundedRect(R(r), rad, rad), br);
    }
    // Onda del clic: la forma exacta en que se cruzan el círculo y el botón, así nunca se sale del borde.
    void Onda(const Color& c, const RectF& r, float rad, PointF o, float radio) {
        const int n = 48;
        std::vector<D2D1_POINT_2F> izq, der;
        float y0 = std::max(r.Y, o.Y - radio), y1 = std::min(r.GetBottom(), o.Y + radio);
        for (int i = 0; i <= n; i++) {
            float y = y0 + (y1 - y0) * (1 - std::cos(3.14159f * i / n)) / 2;   // más puntos en las esquinas
            float d = std::max(0.0f, std::max(r.Y + rad - y, y - (r.GetBottom() - rad)));
            float borde = rad - std::sqrt(std::max(0.0f, rad * rad - d * d));
            float m = std::sqrt(std::max(0.0f, radio * radio - (y - o.Y) * (y - o.Y)));
            float a = std::max(r.X + borde, o.X - m), b = std::min(r.GetRight() - borde, o.X + m);
            if (b <= a) continue;
            izq.push_back(D2D1::Point2F(a, y)); der.push_back(D2D1::Point2F(b, y));
        }
        if (izq.size() < 2) return;
        izq.insert(izq.end(), der.rbegin(), der.rend());
        Com<ID2D1PathGeometry> g; Com<ID2D1GeometrySink> k;
        if (FAILED(fabrica->CreatePathGeometry(g.put())) || FAILED(g->Open(k.put()))) return;
        k->BeginFigure(izq[0], D2D1_FIGURE_BEGIN_FILLED);
        k->AddLines(izq.data() + 1, (UINT32)izq.size() - 1);
        k->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (SUCCEEDED(k->Close())) rt->FillGeometry(g, P(c));
    }
    void AbrirRecorte(const RectF& r) { rt->PushAxisAlignedClip(R(r), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE); }
    void CerrarRecorte() { rt->PopAxisAlignedClip(); }
    void Escribir(const std::wstring& s, float px, const Color& c, const RectF& r, int alin = 0, bool negrita = false, bool varias = false) {
        if (r.Width <= 0) return;
        rt->DrawText(s.c_str(), (UINT32)s.size(), Formato(px, negrita, alin, varias), R(r), P(c),
                     moviendo ? D2D1_DRAW_TEXT_OPTIONS_NO_SNAP : D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
    }
    float Ancho(const std::wstring& s, float px, bool negrita) {
        Com<IDWriteTextLayout> l; DWRITE_TEXT_METRICS m = {};
        if (SUCCEEDED(letras->CreateTextLayout(s.c_str(), (UINT32)s.size(), Formato(px, negrita, 0, false), 2000, 100, l.put()))) l->GetMetrics(&m);
        return m.widthIncludingTrailingWhitespace;
    }

private:
    HWND hwnd = nullptr;
    Com<ID2D1Factory> fabrica; Com<IDWriteFactory> letras;
    Com<ID2D1HwndRenderTarget> rt; Com<ID2D1SolidColorBrush> pincel; Com<ID2D1StrokeStyle> trazo;
    std::map<int, std::unique_ptr<Com<IDWriteTextFormat>>> formatos;
    D2D1::Matrix3x2F base;

    static D2D1_RECT_F R(const RectF& r) { return D2D1::RectF(r.X, r.Y, r.GetRight(), r.GetBottom()); }
    D2D1_COLOR_F F(const Color& c) { return D2D1::ColorF(c.r, c.g, c.b, c.a * alfa); }
    ID2D1Brush* P(const Color& c) { pincel->SetColor(F(c)); return pincel; }
    ID2D1StrokeStyle* Redonda() {
        if (!trazo) fabrica->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND), nullptr, 0, trazo.put());
        return trazo;
    }
    IDWriteTextFormat* Formato(float px, bool negrita, int alin, bool varias) {
        int k = (int)(px * 10) * 100 + alin * 10 + (negrita ? 2 : 0) + (varias ? 1 : 0);
        auto& f = formatos[k];
        if (!f) {
            f = std::make_unique<Com<IDWriteTextFormat>>();
            letras->CreateTextFormat(L"Segoe UI", nullptr, negrita ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                     DWRITE_FONT_STRETCH_NORMAL, px, L"es", f->put());
            IDWriteTextFormat* t = *f;
            t->SetTextAlignment(alin == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER : alin == 2 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
            t->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            t->SetWordWrapping(varias ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
            Com<IDWriteInlineObject> puntos;
            DWRITE_TRIMMING tr = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            if (SUCCEEDED(letras->CreateEllipsisTrimmingSign(t, puntos.put()))) t->SetTrimming(&tr, puntos);
        }
        return *f;
    }
};

// Texto que cambia con una transición: el viejo sube y se va, el nuevo entra desde abajo.
struct TextoVivo {
    std::wstring actual, anterior;
    float t = 1;
    static std::wstring SinNumeros(const std::wstring& s) { std::wstring o; for (wchar_t c : s) if (c < L'0' || c > L'9') o += c; return o; }
    void Poner(const std::wstring& s) {
        if (s == actual) return;
        // Si solo cambian los números (reloj, porcentaje) no hay transición.
        if (!actual.empty() && !gSinAnimaciones && SinNumeros(s) != SinNumeros(actual)) { anterior = actual; t = 0; }
        actual = s;
    }
    bool Paso(float dt) { if (t >= 1) return false; t = std::min(1.0f, t + dt / 0.28f); return true; }
};
