/***************************************************************************
 *   Copyright (C) 2027 by Abderrahman Taha                                *
 *                                                                         *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   51 Franklin Street, Fifth Floor,Boston, MA 02110-1301 USA             *
 ***************************************************************************/
/***************************************************************************\
|*  mathmodparser — numeric operations layer.                                   *|
|*                                                                         *|
|*  Every operation below implements the MathMod numeric semantics EXACTLY  *|
|*  (including the custom algorithms for pow, exp2, log2, log10, cbrt,     *|
|*  asinh, acosh, atanh, hypot, int; the complex erf hybrid; and the       *|
|*  signed-norm "scalarize" comparison rules for complex values).          *|
|*  Bit-exactness matters: MathMod scripts depend on these exact values,   *|
|*  so the operations are reproduced branch for branch.                    *|
\***************************************************************************/

#ifndef MMP_OPS_H
#define MMP_OPS_H

#include <cmath>
#include <complex>
#include <limits>

namespace mmp {
namespace ops {

typedef std::complex<double> Cplx;

// ---------------------------------------------------------------------------
// MathMod constants (the exact literals scripts were calibrated against).
// ---------------------------------------------------------------------------
constexpr double kPi      = 3.1415926535897932384626433832795028841971693993751;
constexpr double kE       = 2.7182818284590452353602874713526624977572;
constexpr double kLog2    = 0.69314718055994530941723212145817656807550013436025525412;
constexpr double kLog2Inv = 1.442695040888963407359924681001892137426645954;
constexpr double kLog10Inv= 0.434294481903251827651128918916605082294397;

// Degree-conversion factors (pi/180 and 180/pi; for complex, computed via
// complex division).
inline double degToRad() { return kPi / 180.0; }
inline double radToDeg() { return 180.0 / kPi; }
inline Cplx   degToRadC(){ return Cplx(kPi) / Cplx(180.0); }
inline Cplx   radToDegC(){ return Cplx(180.0) / Cplx(kPi); }

// ---------------------------------------------------------------------------
// Epsilon (global per type, settable).
// Defaults: double 1e-12, float 1e-5, long double 1e-14, complex: 0.
// ---------------------------------------------------------------------------
double& epsilonD();
Cplx&   epsilonC();

// ---------------------------------------------------------------------------
// Real (double) operations.
// ---------------------------------------------------------------------------
inline double r_abs (double x) { return std::fabs(x); }
inline double r_sqrt(double x) { return std::sqrt(x); }
inline double r_sin (double x) { return std::sin(x); }
inline double r_cos (double x) { return std::cos(x); }
inline double r_tan (double x) { return std::tan(x); }
inline double r_asin(double x) { return std::asin(x); }
inline double r_acos(double x) { return std::acos(x); }
inline double r_atan(double x) { return std::atan(x); }
inline double r_atan2(double y, double x) { return std::atan2(y, x); }
inline double r_sinh(double x) { return std::sinh(x); }
inline double r_cosh(double x) { return std::cosh(x); }
inline double r_tanh(double x) { return std::tanh(x); }
inline double r_exp (double x) { return std::exp(x); }
inline double r_log (double x) { return std::log(x); }
inline double r_floor(double x) { return std::floor(x); }
inline double r_ceil (double x) { return std::ceil(x); }
inline double r_trunc(double x) { return std::trunc(x); }
inline double r_round(double x) { return std::round(x); }
inline double r_erf (double x) { return std::erf(x); }

// Custom implementations (libm shortcuts disabled — see f3_* below):
inline double r_log2 (double x) { return std::log(x) * kLog2Inv; }
inline double r_log10(double x) { return std::log(x) * kLog10Inv; }
inline double r_hypot(double x, double y) { return std::sqrt(x*x + y*y); }
inline double r_asinh(double x) { return std::log(x + std::sqrt(x*x + 1.0)); }
inline double r_acosh(double x) { return std::log(x + std::sqrt(x*x - 1.0)); }
inline double r_atanh(double x) { return std::log((1.0 + x) / (1.0 - x)) * 0.5; }
inline double r_cbrt(double x)
{
    return (x > 0.0 ? std::exp(std::log(x) / 3.0)
          : x < 0.0 ? -std::exp(std::log(-x) / 3.0)
          : 0.0);
}
inline double r_int(double x)
{
    return x < 0.0 ? std::ceil(x - 0.5) : std::floor(x + 0.5);
}
inline double r_sign(double x)
{
    return x > 0.0 ? 1.0 : (x < 0.0 ? -1.0 : 0.0);
}
inline double r_arg(double x) { return x < 0.0 ? -kPi : 0.0; }
inline double r_conj(double x) { return x; }
inline double r_imag(double) { return 0.0; }
inline double r_real(double x) { return x; }
inline double r_polar(double x, double y) { return x * std::cos(y); }
inline double r_min(double a, double b) { return a < b ? a : b; }
inline double r_max(double a, double b) { return a > b ? a : b; }
inline double r_mod(double x, double y) { return std::fmod(x, y); }

// powi: exponentiation by squaring (unsigned exponent).
inline double r_powi(double x, unsigned long y)
{
    double result = 1.0;
    while (y != 0)
    {
        if (y & 1) { result *= x; y -= 1; }
        else       { x *= x;      y /= 2; }
    }
    return result;
}

// isInteger(v): epsilon-tolerant equality against floor(v).
inline bool r_isInteger(double v)
{
    double d = v - std::floor(v);
    return std::fabs(d) <= epsilonD();
}
// isLongInteger(v): v == (long)int(v)
inline bool r_isLongInteger(double v)
{
    return v == (double)(long)r_int(v);
}

// pow — the custom MathMod algorithm, reproduced branch for branch.
inline double r_pow(double x, double y)
{
    if (x == 1.0) return 1.0;
    if (r_isLongInteger(y))
    {
        long iy = (long)r_int(y);
        if (y >= 0.0)
            return r_powi(x, (unsigned long)iy);
        else
            return 1.0 / r_powi(x, (unsigned long)(-iy));
    }
    if (y >= 0.0)
    {
        if (x > 0.0)  return std::exp(std::log(x) * y);
        if (x == 0.0) return 0.0;
        if (!r_isInteger(y * 16.0))
            return -std::exp(std::log(-x) * y);
    }
    else
    {
        if (x > 0.0)  return std::exp(std::log(1.0 / x) * (-y));
        if (x < 0.0)
        {
            if (!r_isInteger(y * (-16.0)))
                return -std::exp(std::log(-1.0 / x) * (-y));
        }
    }
    return std::pow(x, y);
}
inline double r_exp2(double x) { return r_pow(2.0, x); }

// ---------------------------------------------------------------------------
// Complex operations (std::complex<double>).
// std:: functions back these operations (libm-complex semantics under
// __GNUC__).
// ---------------------------------------------------------------------------
inline Cplx c_abs (const Cplx& x) { return std::abs(x); }   // double -> Cplx
inline Cplx c_sqrt(const Cplx& x) { return std::sqrt(x); }
inline Cplx c_exp (const Cplx& x) { return std::exp(x); }
inline Cplx c_log (const Cplx& x) { return std::log(x); }
inline Cplx c_sin (const Cplx& x) { return std::sin(x); }
inline Cplx c_cos (const Cplx& x) { return std::cos(x); }
inline Cplx c_tan (const Cplx& x) { return std::tan(x); }
inline Cplx c_sinh(const Cplx& x) { return std::sinh(x); }
inline Cplx c_cosh(const Cplx& x) { return std::cosh(x); }
inline Cplx c_tanh(const Cplx& x) { return std::tanh(x); }
inline Cplx c_floor(const Cplx& x){ return Cplx(r_floor(x.real()), r_floor(x.imag())); }
inline Cplx c_ceil (const Cplx& x){ return Cplx(r_ceil(x.real()),  r_ceil(x.imag())); }
inline Cplx c_trunc(const Cplx& x){ return Cplx(r_trunc(x.real()), r_trunc(x.imag())); }
inline Cplx c_int  (const Cplx& x){ return Cplx(r_int(x.real()),   r_int(x.imag())); }
inline Cplx c_round(const Cplx& x){ return Cplx(r_round(x.real()), r_round(x.imag())); }
inline Cplx c_sign (const Cplx& x){ return Cplx(r_sign(x.real()),  r_sign(x.imag())); }
inline Cplx c_arg  (const Cplx& x){ return std::arg(x); }
inline Cplx c_conj (const Cplx& x){ return std::conj(x); }
inline Cplx c_imag (const Cplx& x){ return x.imag(); }
inline Cplx c_real (const Cplx& x){ return x.real(); }
inline Cplx c_hypot(const Cplx& x, const Cplx& y) { return c_sqrt(x*x + y*y); }

// polar(r, theta) = (r*cos(theta), r*sin(theta)) — real radius form.
inline Cplx c_polarR(double r, double theta)
{
    return Cplx(r * std::cos(theta), r * std::sin(theta));
}
// polar(complex x, complex y): arguments are supposed to be REAL.
inline Cplx c_polar(const Cplx& x, const Cplx& y)
{
    return c_polarR(x.real(), y.real());
}

inline Cplx c_asinh(const Cplx& x) { return c_log(x + c_sqrt(x*x + Cplx(1.0))); }
inline Cplx c_acosh(const Cplx& x) { return c_log(x + c_sqrt(x*x - Cplx(1.0))); }
inline Cplx c_atanh(const Cplx& x)
{
    return c_log((Cplx(1.0) + x) / (Cplx(1.0) - x)) * Cplx(0.5);
}
inline Cplx c_asin(const Cplx& x)
{
    const Cplx i(0.0, 1.0);
    return -i * c_log(i*x + c_sqrt(Cplx(1.0) - x*x));
}
inline Cplx c_acos(const Cplx& x)
{
    const Cplx i(0.0, 1.0);
    return -i * c_log(x + i * c_sqrt(Cplx(1.0) - x*x));
}
inline Cplx c_atan(const Cplx& x)
{
    const Cplx i(0.0, 1.0);
    return (Cplx(-0.5) * i) * c_log((Cplx(1.0) + i*x) / (Cplx(1.0) - i*x));
}
inline Cplx c_atan2(const Cplx& y, const Cplx& x)
{
    if (y == Cplx()) return c_arg(x);
    if (x == Cplx()) return Cplx(kPi) * Cplx(-0.5);
    Cplx res(c_atan(y / (c_hypot(x, y) + x)));
    return res + res;
}

// pow (complex): exp(y*log(x)) expanded with real/imag shortcuts.
inline Cplx c_pow(const Cplx& x, const Cplx& y)
{
    const Cplx t = (x.imag() != 0.0)
        ? c_log(x)
        : Cplx(std::log(std::fabs(x.real())), r_arg(x.real()));
    return (y.imag() != 0.0)
        ? c_exp(y * t)
        : c_polarR(r_exp(y.real() * t.real()), y.real() * t.imag());
}
inline Cplx c_exp2(const Cplx& x)
{
    return c_polarR(r_exp2(x.real()), x.imag() * kLog2);
}
inline Cplx c_cbrt(const Cplx& x)
{
    if (x.imag() == 0.0) return r_cbrt(x.real());
    const Cplx t = c_log(x);
    return c_polarR(r_exp(t.real() / 3.0), t.imag() / 3.0);
}
inline Cplx c_mod(const Cplx& x, const Cplx& y)
{
    if (y.imag() == 0.0) return r_mod(x.real(), y.real());
    const Cplx n = c_trunc(x / y);
    return x - n * y;
}

// ---------------------------------------------------------------------------
// Complex erf — hybrid algorithm (Taylor / erfi series / near-axis
// expansion / Stieltjes continued fraction), reproduced faithfully.
// ---------------------------------------------------------------------------
inline double erfi_positive(double t)
{
    double s = 0.0, term = t;
    for (int k = 0; k < 4000; ++k)
    {
        s += term;
        if (term == 0.0) break;
        term *= t * t * (2.0*k + 1.0) / ((double)(k+1) * (2.0*k + 3.0));
        if (std::isinf(term)) break;
        if (term < 1e-18 * s) break;
    }
    return 2.0 / std::sqrt(3.14159265358979323846) * s;
}

inline Cplx c_erf(const Cplx& z0)
{
    typedef Cplx C;
    const double sqrtPi = std::sqrt(3.14159265358979323846);
    const double scale = 700.0;   // sizeof(double) >= 8

    C z = z0;
    const bool neg = (z.real() < 0.0);
    if (neg) z = -z;
    const double x = z.real(), y = z.imag();
    const double ay = (y < 0.0) ? -y : y;

    // 1) Taylor series for |z| <= 3
    if (std::hypot(x, ay) <= 3.0)
    {
        C s(0.0), term = z;
        const C z2 = z * z;
        for (int k = 0; k < 400; ++k)
        {
            s += term;
            term *= -z2 * (double)(2*k+1) / ((double)(k+1) * (double)(2*k+3));
            if (term == C(0.0) || std::abs(term) < 1e-19 * std::max(1.0, std::abs(s))) break;
        }
        C res = C(2.0 / sqrtPi) * s;
        return neg ? -res : res;
    }

    // 2) Imaginary axis: erf(iy) = i*sign(y)*erfi(|y|)
    if (x == 0.0)
    {
        const double v = erfi_positive(ay);
        C res(0.0, (y < 0.0) ? -v : v);
        return neg ? -res : res;
    }

    // 3) Near the imaginary axis, small |x|: power-series expansion
    if (x <= 0.5 && ay <= 8.0 && 2.0 * x * ay <= 12.0)
    {
        const double erfi = erfi_positive(ay);
        const double e = std::exp(-ay*ay) * erfi * (y < 0.0 ? -1.0 : 1.0);
        C S(x);
        C cn1(1.0, 0.0);
        C cn(0.0, -2.0 * y);
        C pn(x * x);
        S += cn * pn / 2.0;
        for (int n = 1; n < 400; ++n)
        {
            pn *= x;
            const C cn2 = (-2.0 * cn1 - C(0.0, 2.0 * y) * cn) / (double)(n + 1);
            const C contrib = cn2 * pn / (double)(n + 2);
            S += contrib;
            if (contrib == C(0.0)
                || std::abs(contrib) < 1e-19 * std::max(1.0, std::abs(S))) break;
            cn1 = cn; cn = cn2;
        }
        const C D = (2.0 / sqrtPi) * C(S.imag(), -S.real()) * (1.0 / e);
        const C base(0.0, (y < 0.0) ? -erfi : erfi);
        C res = base * (C(1.0, 0.0) + D);
        return neg ? -res : res;
    }

    // 4) Stieltjes continued fraction
    const double re = ay*ay - x*x;
    if (re >= 2.0 * scale + 20.0)
    {
        const double ph = std::sin(2.0 * x * ay), qh = std::cos(2.0 * x * ay);
        const double sgn = (y < 0.0) ? -1.0 : 1.0;
        const double infv = std::numeric_limits<double>::infinity();
        const double rr = (ph == 0.0) ? 0.0 : std::copysign(infv, ph * sgn);
        const double ii = (qh == 0.0) ? 0.0 : std::copysign(infv, qh * sgn);
        C res(rr, ii);
        return neg ? -res : res;
    }
    C V(0.0, 0.0);
    for (int k = 1024; k >= 1; --k)
    {
        const C b = z * ((k & 1) ? 2.0 : 1.0);
        V = (double)k / (b + V);
    }
    const C G = C(1.0) / (z + V);
    C res;
    if (re <= scale)
        res = C(1.0) - std::exp(-(z*z)) * G / sqrtPi;
    else
    {
        const double e1 = (re - scale) * 0.5;
        const C A = std::exp(e1) * G / sqrtPi;
        const C B = A * C(std::cos(2.0 * x * y), -std::sin(2.0 * x * y));
        const C C2 = B * std::exp(e1);
        res = C(1.0) - C2 * C(std::exp(scale), 0.0);
    }
    return neg ? -res : res;
}

// ---------------------------------------------------------------------------
// Complex comparison rules: "scalarize" — signed squared norm (sign taken
// from the real part), plus epsilon handling.
// ---------------------------------------------------------------------------
inline double scalarizeC(const Cplx& z)
{
    double res = std::norm(z);            // re*re + im*im
    if (z.real() < 0.0) res = -res;
    return res;
}

// min/max use the RAW scalarized '<' / '>' (no epsilon), unlike the
// epsilon-tolerant comparison opcodes below.
inline Cplx c_min(const Cplx& a, const Cplx& b)
{ return scalarizeC(a) <  scalarizeC(b) ? a : b; }
inline Cplx c_max(const Cplx& a, const Cplx& b)
{ return scalarizeC(a) >  scalarizeC(b) ? a : b; }

inline bool cEqual(const Cplx& x, const Cplx& y)
{
    // |x-y| <= Epsilon<Cplx>::value, compared via scalarize
    const Cplx d = std::abs(x - y);
    return scalarizeC(d) <= scalarizeC(epsilonC());
}
inline bool cNEqual(const Cplx& x, const Cplx& y)
{
    const Cplx d = std::abs(x - y);
    return scalarizeC(d) > scalarizeC(epsilonC());
}
inline bool cLess(const Cplx& x, const Cplx& y)
{
    const Cplx yr = y - epsilonC();
    return scalarizeC(x) < scalarizeC(yr);
}
inline bool cLessOrEq(const Cplx& x, const Cplx& y)
{
    const Cplx yr = y + epsilonC();
    return scalarizeC(x) <= scalarizeC(yr);
}
inline bool cTruth(const Cplx& d)
{
    // |d| >= 0.5, compared via scalarize
    const Cplx a = std::abs(d);
    return scalarizeC(a) >= scalarizeC(Cplx(0.5));
}

// ---------------------------------------------------------------------------
// Real comparison rules (epsilon-tolerant equality/less-than/...).
// ---------------------------------------------------------------------------
inline bool rEqual(double x, double y)
{
    return std::fabs(x - y) <= epsilonD();
}
inline bool rNEqual(double x, double y)
{
    return std::fabs(x - y) > epsilonD();
}
inline bool rLess(double x, double y)   { return x <  y - epsilonD(); }
inline bool rLessOrEq(double x, double y){ return x <= y + epsilonD(); }
inline bool rTruth(double d)            { return std::fabs(d) >= 0.5; }

} // namespace ops

// Complex-type trait (shared by ops dispatch, scalar eval and the VM).
template<typename T> struct MmpIsComplex : std::false_type {};
template<typename T> struct MmpIsComplex<std::complex<T> > : std::true_type {};

namespace ops {
// Epsilon: global per type, settable via setEpsilon.
// Defaults: double 1e-12; complex<double> 1e-12 (as Cplx(1e-12, 0)).
inline double& epsilonD() { static double v = 1e-12; return v; }
inline Cplx&   epsilonC() { static Cplx v(1e-12, 0.0); return v; }
} // namespace ops

// ---------------------------------------------------------------------------
// Type-dispatched operations (double / complex<double>) — the std::
// complex paths apply for double under __GNUC__.
// ---------------------------------------------------------------------------
template<typename T> T f3_abs (const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_abs(x); else return ops::r_abs(x); }
template<typename T> T f3_sqrt(const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_sqrt(x); else return ops::r_sqrt(x); }
template<typename T> T f3_sin (const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_sin(x); else return ops::r_sin(x); }
template<typename T> T f3_cos (const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_cos(x); else return ops::r_cos(x); }
template<typename T> T f3_tan (const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_tan(x); else return ops::r_tan(x); }
template<typename T> T f3_asin(const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_asin(x); else return ops::r_asin(x); }
template<typename T> T f3_acos(const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_acos(x); else return ops::r_acos(x); }
template<typename T> T f3_atan(const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_atan(x); else return ops::r_atan(x); }
template<typename T> T f3_sinh(const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_sinh(x); else return ops::r_sinh(x); }
template<typename T> T f3_cosh(const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_cosh(x); else return ops::r_cosh(x); }
template<typename T> T f3_tanh(const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_tanh(x); else return ops::r_tanh(x); }
template<typename T> T f3_exp (const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_exp(x); else return ops::r_exp(x); }
template<typename T> T f3_log (const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_log(x); else return ops::r_log(x); }
template<typename T> T f3_floor(const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_floor(x); else return ops::r_floor(x); }
template<typename T> T f3_ceil (const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_ceil(x); else return ops::r_ceil(x); }
template<typename T> T f3_trunc(const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_trunc(x); else return ops::r_trunc(x); }
template<typename T> T f3_round(const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_round(x); else return ops::r_round(x); }
template<typename T> T f3_int  (const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_int(x); else return ops::r_int(x); }
template<typename T> T f3_sign (const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_sign(x); else return ops::r_sign(x); }
template<typename T> T f3_erf  (const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_erf(x); else return ops::r_erf(x); }
template<typename T> T f3_cbrt (const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_cbrt(x); else return ops::r_cbrt(x); }
template<typename T> T f3_asinh(const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_asinh(x); else return ops::r_asinh(x); }
template<typename T> T f3_acosh(const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_acosh(x); else return ops::r_acosh(x); }
template<typename T> T f3_atanh(const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_atanh(x); else return ops::r_atanh(x); }
template<typename T> T f3_arg  (const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_arg(x); else return ops::r_arg(x); }
template<typename T> T f3_conj (const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_conj(x); else return ops::r_conj(x); }
template<typename T> T f3_imag (const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_imag(x); else return ops::r_imag(x); }
template<typename T> T f3_real (const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_real(x); else return ops::r_real(x); }
template<typename T> T f3_atan2(const T& a, const T& b)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_atan2(a, b); else return ops::r_atan2(a, b); }
template<typename T> T f3_hypot(const T& a, const T& b)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_hypot(a, b); else return ops::r_hypot(a, b); }
// hexId(u, v): colour id 0..2 of the unit hexagon cell containing (u, v)
// (cube-rounded axial coordinates; neighbours always differ). Used for
// POV-style hexagon tiling. Complex parsers get the real parts.
template<typename T> T f3_hexid(const T& a, const T& b)
{
    double u = 0.0, v = 0.0;
    if constexpr (MmpIsComplex<T>::value) { u = a.real(); v = b.real(); }
    else                                  { u = double(a); v = double(b); }
    const double q = 0.57735026918962576 * u - 0.33333333333333331 * v;
    const double r = 0.66666666666666663 * v;
    const double x = q, z = r, y = -x - z;
    double rx = std::floor(x + 0.5), ry = std::floor(y + 0.5), rz = std::floor(z + 0.5);
    const double dx = std::fabs(rx - x), dy = std::fabs(ry - y), dz = std::fabs(rz - z);
    if (dx > dy && dx > dz)      rx = -ry - rz;
    else if (dy > dz)            ry = -rx - rz;
    else                         rz = -rx - ry;
    double c = std::fmod(rx - rz, 3.0);
    if (c < 0.0) c += 3.0;
    if constexpr (MmpIsComplex<T>::value) return T(std::complex<double>(c, 0.0));
    else                                   return T(c);
}
template<typename T> T f3_min  (const T& a, const T& b)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_min(a, b); else return ops::r_min(a, b); }
template<typename T> T f3_max  (const T& a, const T& b)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_max(a, b); else return ops::r_max(a, b); }
template<typename T> T f3_mod  (const T& a, const T& b)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_mod(a, b); else return ops::r_mod(a, b); }
template<typename T> T f3_pow  (const T& a, const T& b)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_pow(a, b); else return ops::r_pow(a, b); }
template<typename T> T f3_polar(const T& a, const T& b)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_polar(a, b); else return ops::r_polar(a, b); }

// log2/log10 are log(x) * constant for both real and complex.
template<typename T> T f3_log2 (const T& x) { return f3_log(x) * (T)ops::kLog2Inv; }
template<typename T> T f3_log10(const T& x) { return f3_log(x) * (T)ops::kLog10Inv; }
// exp2 = pow(2, x) for reals; polar form for complex.
template<typename T> T f3_exp2(const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::c_exp2(x); else return ops::r_exp2(x); }

template<typename T> bool f3_truth(const T& x)
{ if constexpr (MmpIsComplex<T>::value) return ops::cTruth(x); else return ops::rTruth(x); }
template<typename T> bool f3_eq(const T& a, const T& b)
{ if constexpr (MmpIsComplex<T>::value) return ops::cEqual(a, b); else return ops::rEqual(a, b); }
template<typename T> bool f3_ne(const T& a, const T& b)
{ if constexpr (MmpIsComplex<T>::value) return ops::cNEqual(a, b); else return ops::rNEqual(a, b); }
template<typename T> bool f3_lt(const T& a, const T& b)
{ if constexpr (MmpIsComplex<T>::value) return ops::cLess(a, b); else return ops::rLess(a, b); }
template<typename T> bool f3_le(const T& a, const T& b)
{ if constexpr (MmpIsComplex<T>::value) return ops::cLessOrEq(a, b); else return ops::rLessOrEq(a, b); }

} // namespace mmp

#endif // MMP_OPS_H