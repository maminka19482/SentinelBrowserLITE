#include "fixture.h"

namespace {
sbl::ScriptUpdate exercise_fonts(const std::string& js) {
    const auto result = css_script(R"JS(
        function check(cond, message) { if (!cond) throw Error(message); }
        (async function() {
            const fonts = document.fonts;
    )JS" + js + R"JS(
            document.title = 'ok';
        })().catch(e => { document.title = e + ' ' + e.stack; });
    )JS");
    if(result.title != "ok") std::fprintf(stderr,"Font loading: %s\n",result.title.c_str());
    CHECK(result.title == "ok" && result.fetches.empty());
    return result;
}
}

CSS_TEST(font_loading) {
    const auto page = exercise_fonts(R"JS(
        const face = new FontFace('Heading Font', 'local(NoSuchFont01234),local("Consolas")', {
          unicodeRange:'U+4??, U+41-5a', display:'swap', weight:'300 500', featureSettings:'"kern" off'
        });
        check(face.status === 'unloaded' && face.style === 'normal' && face.weight === '300 500' &&
              face.display === 'swap' && face.featureSettings === '"kern" off', 'descriptors');
        check(fonts instanceof FontFaceSet && fonts === document.fonts && fonts.add(face) === fonts &&
              fonts.add(face).size === 1 && fonts.has(face) && Array.from(fonts)[0] === face, 'set');
        check(!fonts.check('400 25px "Heading Font"','A') && fonts.check('25px Heading Font','ä'), 'unicode match');
        check(fonts.status === 'loaded' && (await fonts.ready) === fonts, 'initial ready');
        const seen = [], previous = fonts.ready;
        fonts.onloading = e => seen.push(e.type);
        fonts.addEventListener('loadingdone', e => seen.push(e instanceof FontFaceSetLoadEvent && e instanceof Event &&
            Object.isFrozen(e.fontfaces) && e.fontfaces[0] === face && e.target === fonts && !e.bubbles));
        const promise = fonts.load('25px "Heading Font"','ABC');
        check(face.status === 'loading' && fonts.status === 'loading' && previous !== fonts.ready &&
              face.load() === face.loaded, 'loading');
        check((await promise)[0] === face && await face.loaded === face && await fonts.ready === fonts, 'loaded');
        check(face.status === 'loaded' && fonts.status === 'loaded' && fonts.check('25px Heading Font','ABC') &&
              seen.join() === 'loading,true', 'events ' + seen.join());
        const span = document.createElement('span'); span.textContent='IIIIII'; span.style.font='30px Heading Font';
        document.body.appendChild(span);
    )JS");
    CHECK(page.html.find("@font-face") != std::string::npos);
    exercise_fonts(R"JS(
        const face = new FontFace('Heading','local(Consolas)');
        check(!face.features.size && !face.variations.length && !face.palettes.length, 'unloaded metadata');
        await face.load();
        const features = face.features;
        check(features === face.features && features instanceof FontFaceFeatures && features.has('salt') &&
              !features.has('abcd') && !features.add && features.size === [...features].length, 'feature tags');
        let seen = 0;
        features.forEach((tag,value,set) => { if (set === features && tag === value) seen++; });
        check(seen === features.size && Object.isFrozen(face.variations) && face.palettes.item(0) === null, 'metadata');
        const variable = new FontFace('Variable','local("Cascadia Mono"),local("Segoe UI Variable")');
        // These variable fonts ship with newer versions of Windows.
        if (await variable.load().catch(() => false)) {
          const axis = variable.variations.find(axis => axis.axisTag === 'wght');
          check(axis instanceof FontFaceVariationAxis && axis.name && axis.minimumValue < axis.defaultValue &&
            axis.maximumValue > axis.defaultValue,'variable weight '+variable.variations.length);
        }
        const emoji = await new FontFace('Color','local("Segoe UI Emoji")').load();
        const palettes = emoji.palettes, first = palettes[0];
        check(palettes instanceof FontFacePalettes && palettes === emoji.palettes && palettes.length > 0 &&
            first === palettes.item(0) && first instanceof FontFacePalette && !palettes[palettes.length], 'palettes');
        check(first.length > 1 && /^#[0-9a-f]{8}$/.test(first[0]) && first.item(0) === first[0] &&
            first.item(first.length) === null && first[first.length] === undefined && 0 in first &&
            typeof first.usableWithDarkBackground === 'boolean' && typeof first.usableWithLightBackground === 'boolean', 'colors');
    )JS");
    exercise_fonts(R"JS(
        const bad = new FontFace('Missing','url(unknown.woff)');
        const local = new FontFace('Missing','local(NoSuchFont0123456789)');
        const set = new FontFaceSet([bad,local]);
        let failed;
        set.onloadingerror = e => failed = e.fontfaces;
        const result = await Promise.allSettled([bad.load(),local.load()]);
        await set.ready;
        check(result.every(r=>r.status === 'rejected' && r.reason.name === 'NetworkError') &&
              bad.status === 'error' && local.status === 'error' && failed.length === 2, 'failure');
        check(set.delete(bad) && !set.delete(bad) && set.size === 1,'deletion');
        set.clear(); check(set.size === 0, 'clear');
        let syntax = '';
        const face = new FontFace('Valid','local(Arial)',{ascentOverride:'100%'});
        try { face.weight = '-1'; } catch(e) { if (e.name === 'SyntaxError') syntax += 'w'; }
        try { await fonts.load('bad'); } catch(e) { if (e.name === 'SyntaxError') syntax += 'l'; }
        try { fonts.check('12px'); } catch(e) { if (e.name === 'SyntaxError') syntax += 'c'; }
        try { await new FontFace('Bad','local()').loaded; } catch(e) { if (e.name === 'SyntaxError') syntax += 's'; }
        check(syntax === 'wlcs' && face.weight === 'normal' && face.ascenderOverride === '100%', 'syntax ' + syntax);
        check(!CSS.supports('font','12px') && !CSS.supports('font-family','Arial,'), 'missing family');
        face.family = 'Adjusted'; face.weight='bold'; face.stretch='expanded'; face.variant='small-caps';
        check(face.family === 'Adjusted' && face.weight === 'bold' && face.stretch === 'expanded' &&
              face.variant === 'small-caps', 'editing');
        fonts.add(face); await face.load(); fonts.clear(); check(!fonts.has(face), 'unregister');
    )JS");
    exercise_fonts(R"JS(
        const literal = new FontFace('"Smith, Mono"','local(Consolas)');
        const keyword = new FontFace('"monospace"','local(Arial)');
        const medium = new FontFace('Weight','local(Consolas)',{weight:'500'});
        const light = new FontFace('Weight','local(Arial)',{weight:'390'});
        const set = new FontFaceSet([literal,keyword,medium,light]);
        check((await set.load('20px "Smith, Mono", monospace'))[0] === literal &&
              keyword.status === 'unloaded', 'literal family');
        check((await set.load('20px "monospace"'))[0] === keyword,'quoted generic');
        check((await set.load('400 20px Weight'))[0] === medium && light.status === 'unloaded',
              'normal weight searches up through 500 first');
    )JS");
    exercise_fonts(R"JS(
        const sheet = document.createElement('style');
        sheet.textContent = '@font-face{font-family:Demo;src:local(Arial);font-weight:bold}'+
          '@font-face{font-family:Demo;src:local(Consolas)}';
        document.head.appendChild(sheet);
        const [bold,normal] = fonts;
        check(fonts.size === 2 && !fonts.delete(bold) && fonts.size === 2,'connected');
        fonts.clear(); check(fonts.size === 2, 'connected clear');
        const loaded = await fonts.load('bold 20px Demo');
        check(loaded.length === 1 && loaded[0] === bold && normal.status === 'unloaded','weight match');
        sheet.sheet.disabled = true;
        check(fonts.size === 0, 'sheet disabled');
        sheet.sheet.disabled = false;
        check(fonts.size === 2 && fonts.has(bold), 'rule identity');
        sheet.sheet.deleteRule(0);
        check(fonts.size === 1 && fonts.has(normal), 'rule removal');
    )JS");
    CssPage render;
    const auto width = [&](const std::string& family, const std::string& source = "") {
        render.load("<style>body{margin:0;background:white}span{font:30px " + family + "}"
            "i{display:inline-block;background:red;width:3px;height:14px}</style>"
            "<span>IIIIII</span><i></i>" + source);
        render.paint();
        for(int x = 0; x < 520; ++x) for(int y = 0; y < 120; ++y)
            if(render.pixel(x,y) == RGB(255,0,0)) return x;
        return 0;
    };
    const auto installed = width("Consolas"), fallback = width("Arial");
    CHECK(installed && fallback && installed != fallback);
    CHECK(width("NotInstalledSentinel, Consolas, Arial") == installed);
    CHECK(width("'Not, Installed', ui-monospace") == installed);
    CHECK(width("MONOSPACE") == installed);
    CHECK(width("'monospace',Arial") == fallback);
    CHECK(width("Missing, Arial, Consolas") == fallback);
    CHECK(width("Missing, 'Smith, Mono', Arial","<style>@font-face{font-family:'Smith, Mono';src:local(Consolas)}</style>") == installed);
    CHECK(width("Missing, Title, Arial","<style>@font-face{font-family:Title;src:url(title.woff2)}</style>") == fallback);
    const auto script_css = page.html.substr(page.html.find("<style>"));
    CHECK(width("Heading Font",script_css) == installed);
    CHECK(width("Arial","<style>@font-face{font-family:Arial;src:local(Consolas)}</style>") == installed);
    CHECK(width("Arial","<style>@font-face{font-family:Arial;src:local(Consolas);size-adjust:150%}</style>") > installed);
    CHECK(width("Arial","<style>@font-face{font-family:Arial;src:url(unknown.woff)}</style>") == fallback);
    CHECK(width("Arial","<style>@media print{@font-face{font-family:Arial;src:local(Consolas)}}</style>") == fallback);
    CHECK(width("Title, Arial","<style>@media (max-width:400px){@font-face{font-family:Title;src:local(Consolas)}}</style>") == fallback);
    for(const auto viewport : {360,520,360,520}) {
        render.resize(viewport, 340);
        render.paint();
        int x = 0;
        for(; x < viewport; ++x) {
            int y = 0;
            while(y < 120 && render.pixel(x,y) != RGB(255,0,0)) ++y;
            if(y < 120) break;
        }
        CHECK(x == (viewport <= 400 ? installed : fallback));
    }
    CHECK(width("Arial") == fallback);
}
