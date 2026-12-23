"""Build the Koppile launcher (launcher/src) with the Visual Studio Build Tools: build/launcher/KoppileLauncher.exe.

  python tools/build_launcher.py [--webview2 <WebView2 SDK folder>] [--out <folder>]

Needs Microsoft's WebView2 SDK (the NuGet package Microsoft.Web.WebView2, unpacked; KOPPILE_WEBVIEW2 or --webview2, or
build/deps/webview2). The exe holds no game code or data. It finds launcher/launcher.html and tools/ by looking upwards
from where it is.
"""
import argparse, glob, os, re, shutil, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def sdk(given):
    c = [given or os.environ.get('KOPPILE_WEBVIEW2'), os.path.join(ROOT, 'build', 'deps', 'webview2')]
    c += sorted(glob.glob(os.path.join(ROOT, 'build', 'deps', 'webview2', '*')) + glob.glob(r'D:\Tools\webview2\*'), reverse=True)
    for d in c:
        if d and os.path.isfile(os.path.join(d, 'build', 'native', 'include', 'WebView2.h')): return os.path.join(d, 'build', 'native')
    sys.exit('The WebView2 SDK was not found. Unpack the NuGet package Microsoft.Web.WebView2 and pass --webview2 <folder>.')


def vs_env():
    if os.environ.get('VSCMD_VER'): return dict(os.environ)
    vw = os.path.join(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'), 'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
    if not os.path.isfile(vw): sys.exit('Visual Studio (or its Build Tools) with the C++ workload is required.')
    vs = subprocess.run([vw, '-latest', '-products', '*', '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property',
                         'installationPath'], capture_output=True, text=True).stdout.strip()
    if not vs: sys.exit('No Visual Studio install with the C++ x64 tools was found.')
    r = subprocess.run('cmd /s /c ""%s" -arch=amd64 -host_arch=amd64 -no_logo 2>nul && set"' % os.path.join(vs, 'Common7', 'Tools', 'VsDevCmd.bat'),
                       capture_output=True, text=True, errors='replace')
    return dict(l.split('=', 1) for l in r.stdout.splitlines() if '=' in l)


def version():
    v = [re.search(r'#define %s "(\d+\.\d+\.\d+)"' % n, open(os.path.join(ROOT, *p.split('/')), encoding='utf-8').read()).group(1)
         for n, p in (('KOPPILE_VERSION', 'launcher/src/app.h'), ('KOPPILE_ENGINE_VERSION', 'engine/runtime/rt.h'))]
    if v[0] != v[1]: sys.exit('The launcher says version %s and the engine %s: make them the same.' % tuple(v))
    return v[0]


def resources(out, name, what):
    """launcher.rc: the icon and what Windows shows under Properties > Details (a program without them looks suspicious to antivirus tools)."""
    v = version(); n = v.replace('.', ',') + ',0'
    info = {'CompanyName': 'Dvrkie13', 'FileDescription': what, 'FileVersion': v, 'InternalName': name, 'OriginalFilename': name + '.exe',
            'ProductName': 'Koppile', 'ProductVersion': v, 'LegalCopyright': 'AGPL-3.0. Unofficial, not affiliated with Nintendo.'}
    shutil.copy(os.path.join(ROOT, 'art', 'icon.ico'), os.path.join(out, 'icon.ico'))      # our own icon, 16 to 256 px (tools/make_icon.py)
    with open(os.path.join(out, 'launcher.rc'), 'w') as f:
        f.write('1 ICON "icon.ico"\n1 VERSIONINFO FILEVERSION %s PRODUCTVERSION %s FILEOS 0x40004 FILETYPE 1\nBEGIN\nBLOCK "StringFileInfo"\nBEGIN\nBLOCK "040904B0"\nBEGIN\n%s'
                'END\nEND\nBLOCK "VarFileInfo"\nBEGIN\nVALUE "Translation", 0x409, 1200\nEND\nEND\n' % (n, n, ''.join('VALUE "%s", "%s"\n' % i for i in info.items())))


def build(out, webview2):
    out = os.path.abspath(out); os.makedirs(out, exist_ok=True); wv = sdk(webview2); resources(out, 'KoppileLauncher', 'Koppile launcher')
    env = vs_env(); tmp = os.path.join(out, 'tmp'); os.makedirs(tmp, exist_ok=True); env['TMP'] = env['TEMP'] = tmp
    src = [os.path.join(ROOT, 'launcher', 'src', n) for n in ('main.cpp', 'flow.cpp', 'files.cpp')]
    def run(cmd):
        r = subprocess.run(cmd, cwd=out, env=env, capture_output=True, text=True, errors='replace', shell=True)
        if r.returncode: sys.exit((r.stdout + r.stderr)[-4000:])
    run('rc /nologo launcher.rc')
    libs = 'user32.lib gdi32.lib ole32.lib oleaut32.lib shell32.lib shlwapi.lib advapi32.lib dwmapi.lib version.lib uuid.lib runtimeobject.lib'
    run('cl /nologo /std:c++20 /O2 /MT /EHsc /W3 /utf-8 /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00 /I"%s" %s launcher.res /Fe:KoppileLauncher.exe /link '
        '/SUBSYSTEM:WINDOWS "%s" %s' % (os.path.join(wv, 'include'), ' '.join('"%s"' % s for s in src),
                                        os.path.join(wv, 'x64', 'WebView2LoaderStatic.lib'), libs))
    print('Built', os.path.join(out, 'KoppileLauncher.exe'), os.path.getsize(os.path.join(out, 'KoppileLauncher.exe')) // 1024, 'KB')


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--webview2')
    ap.add_argument('--out', default=os.path.join(ROOT, 'build', 'launcher'))
    a = ap.parse_args()
    build(a.out, a.webview2)
