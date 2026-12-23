// mm_native — Phase 2b proof of concept:
// the Qt-free MathMod ray tracer rendering inside a native AppKit window.
// No Qt anywhere: engine sources + AppKit only.
//
//   build:  clang++ -std=c++17 -fobjc-arc -O2 mm_native/main.mm \
//             raytracer/raytracer.cpp mathmodparser/mmp_parse.cc \
//             mathmodparser/mmp_vm.cc -I. -framework AppKit \
//             -framework CoreGraphics -o mm_native/mm_native
//   run:    mm_native/mm_native              (opens a window)
//           mm_native/mm_native --render /tmp/out.png   (headless PNG)

#import <AppKit/AppKit.h>
#include "raytracer/raytracer.h"
#include <cstdio>
#include <string>

using namespace raytracer;

// The honey preset (same values as the bridge's "Honey" material), applied
// directly to the engine Surface — the presets live GUI-side, the engine
// only sees plain fields.
static Surface honeyBlob()
{
    Surface s;
    s.kind = Surface::Implicit;
    s.implicitExpr =
        "min(sqrt(x*x+y*y+((z-0.42)/0.42)*((z-0.42)/0.42))-0.95,"
        "sqrt(x*x+y*y+(z-1.05)*(z-1.05))-0.38)";
    s.hasTint = true; s.tint = Rgba{0.92, 0.55, 0.08, 1};
    s.glass = true; s.glassIor = 1.47;
    s.glassFadeDist = 0.55; s.glassFadePower = 2.0;
    s.glassGlow = 0.35;
    s.subsurface = 0.5;
    s.hasShininess = true; s.shininess = 90;
    s.hasBound = true; s.boundCenter = Vec3(0, 0, 0.8); s.boundRadius = 2.2;
    s.shading.mode = Shading::Texture;
    s.shading.texture = {"0.92", "0.55", "0.08", "1"};
    return s;
}

static Surface hexFloor()
{
    Surface fl;
    fl.kind = Surface::Implicit;
    fl.implicitExpr = "z+0.02";
    fl.hasBound = true; fl.boundCenter = Vec3(0, 0, 0); fl.boundRadius = 30;
    fl.shading.mode = Shading::Texture;
    // POV-style 3-tone hexagon tiling via the hexId() builtin.
    const std::string c = "(hexId(x/(0.35),y/(0.35)))";
    const std::string hi = "(" + c + ">1.5)";
    const std::string lo = "(1-" + c + ">0.5)";
    const std::string mid = "(1-" + lo + "-" + hi + ")";
    const std::string chk = "((" + lo + "*0.33+(" + mid + ")*0.575+(" + hi + ")*0.82))";
    fl.shading.texture = {chk, chk, chk, "1"};
    fl.noReflection = true;
    return fl;
}

static MmImage renderScene(int W, int H)
{
    RayTracer rt;
    rt.addSurface(honeyBlob());
    rt.addSurface(hexFloor());

    Camera cam;
    cam.position = Vec3(0.8, -4.6, 1.9);
    cam.target = Vec3(0, 0, 0.55);
    cam.up = Vec3(0, 0, 1);
    cam.fovDegrees = 42;
    rt.setCamera(cam);

    rt.clearLights();
    Light key;                       // back key — the through-glow test
    key.position = Vec3(-1.0, 5.5, 3.6);
    key.ambient = Rgba{0, 0, 0, 1};
    key.diffuse = Rgba{1.3, 1.2, 1.0, 1};
    key.specular = Rgba{0.9, 0.9, 0.9, 1};
    key.shininess = 90; key.radius = 0.1;
    rt.addLight(key);
    Light fill;
    fill.position = Vec3(3.0, -3.5, 3.0);
    fill.ambient = Rgba{0.06, 0.06, 0.08, 1};
    fill.diffuse = Rgba{0.45, 0.48, 0.6, 1};
    fill.specular = Rgba{0.4, 0.4, 0.4, 1};
    fill.shininess = 30;
    rt.addLight(fill);

    rt.setSkyGradient(Rgba{0.28, 0.30, 0.98, 1}, Rgba{0.62, 0.62, 0.92, 1},
                      Vec3(0, 0, 1));
    rt.setSkyGradientPower(5.0);
    rt.setSkyClouds(0.6);
    rt.setToneMapping(2);            // filmic
    rt.setAntiAliasing(4);
    return rt.render(W, H);
}

// MmImage -> NSImage. The 0xAARRGGBB layout matches the canonical
// 32-bit macOS RGB bitmap (bytes B,G,R,A in memory), so the pixel buffer
// can be adopted directly.
static NSImage* imageFromMm(const MmImage& mm)
{
    NSBitmapImageRep* rep =
        [[NSBitmapImageRep alloc]
            initWithBitmapDataPlanes:nullptr
                          pixelsWide:(int)mm.width
                          pixelsHigh:(int)mm.height
                       bitsPerSample:8
                     samplesPerPixel:4
                            hasAlpha:YES
                            isPlanar:NO
                      colorSpaceName:NSDeviceRGBColorSpace
                         bytesPerRow:(int)mm.width * 4
                        bitsPerPixel:32];
    if (!rep || ![rep bitmapData])
        return nil;
    // NOTE: the &planes out-parameter is NOT updated on recent macOS —
    // the allocated buffer is only reachable via [rep bitmapData].
    // MmImage words are 0xAARRGGBB (memory B,G,R,A on little-endian);
    // NSBitmapImageRep/NSDeviceRGBColorSpace expects memory R,G,B,A —
    // swap the red and blue channels while copying (verified empirically:
    // without the swap the sky renders pink and amber glass renders blue).
    {
        unsigned char* dst = (unsigned char*)[rep bitmapData];
        const unsigned* src = mm.pixels.data();
        for (size_t i = 0; i < mm.pixels.size(); ++i)
        {
            const unsigned p = src[i];
            dst[4*i + 0] = (unsigned char)((p >> 16) & 0xFF);   // R
            dst[4*i + 1] = (unsigned char)((p >> 8) & 0xFF);    // G
            dst[4*i + 2] = (unsigned char)(p & 0xFF);           // B
            dst[4*i + 3] = (unsigned char)((p >> 24) & 0xFF);   // A
        }
    }
    NSImage* img = [[NSImage alloc] initWithData:[rep TIFFRepresentation]];
    return img;
}

static bool renderToFile(const MmImage& mm, const std::string& path)
{
    NSBitmapImageRep* rep =
        [[NSBitmapImageRep alloc]
            initWithBitmapDataPlanes:nullptr
                          pixelsWide:(int)mm.width
                          pixelsHigh:(int)mm.height
                       bitsPerSample:8
                     samplesPerPixel:4
                            hasAlpha:YES
                            isPlanar:NO
                      colorSpaceName:NSDeviceRGBColorSpace
                         bytesPerRow:(int)mm.width * 4
                        bitsPerPixel:32];
    if (!rep || ![rep bitmapData])
        return false;
    // NOTE: the &planes out-parameter is NOT updated on recent macOS —
    // the allocated buffer is only reachable via [rep bitmapData].
    // MmImage words are 0xAARRGGBB (memory B,G,R,A on little-endian);
    // NSBitmapImageRep/NSDeviceRGBColorSpace expects memory R,G,B,A —
    // swap the red and blue channels while copying (verified empirically:
    // without the swap the sky renders pink and amber glass renders blue).
    {
        unsigned char* dst = (unsigned char*)[rep bitmapData];
        const unsigned* src = mm.pixels.data();
        for (size_t i = 0; i < mm.pixels.size(); ++i)
        {
            const unsigned p = src[i];
            dst[4*i + 0] = (unsigned char)((p >> 16) & 0xFF);   // R
            dst[4*i + 1] = (unsigned char)((p >> 8) & 0xFF);    // G
            dst[4*i + 2] = (unsigned char)(p & 0xFF);           // B
            dst[4*i + 3] = (unsigned char)((p >> 24) & 0xFF);   // A
        }
    }
    NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG
                                    properties:@{}];
    return [png writeToFile:[NSString stringWithUTF8String:path.c_str()]
                  atomically:YES];
}

@interface MMDelegate : NSObject <NSApplicationDelegate>
@end
@implementation MMDelegate
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)app
{
    return YES;
}
@end

int main(int argc, char** argv)
{
    std::string outPath = "/tmp/mm_native.png";
    bool headless = false;
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--render" && i + 1 < argc)
        { outPath = argv[++i]; headless = true; }

    const int W = 800, H = 600;
    fprintf(stderr, "[mm_native] rendering %dx%d (no Qt involved)...\n", W, H);
    MmImage mm = renderScene(W, H);
    if (mm.isNull()) { fprintf(stderr, "[mm_native] render failed\n"); return 1; }

    if (headless)
    {
        if (renderToFile(mm, outPath))
            fprintf(stderr, "[mm_native] saved %s\n", outPath.c_str());
        return 0;
    }

    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        MMDelegate* delegate = [[MMDelegate alloc] init];
        [app setDelegate:delegate];

        NSImage* img = imageFromMm(mm);
        NSImageView* view = [[NSImageView alloc] initWithFrame:NSMakeRect(0, 0, W, H)];
        [view setImage:img];
        [view setFrameSize:NSMakeSize(W, H)];

        NSWindow* win = [[NSWindow alloc]
            initWithContentRect:NSMakeRect(0, 0, W, H)
                      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable)
                        backing:NSBackingStoreBuffered
                          defer:NO];
        [win setTitle:@"MathMod native ray tracer (Qt-free engine PoC)"];
        [win setContentView:view];
        [win center];
        [win makeKeyAndOrderFront:nil];
        [app activateIgnoringOtherApps:YES];
        [app run];
    }
    return 0;
}
