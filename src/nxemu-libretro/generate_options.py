"""Generate libretro options from NxEmu's persisted scalar setting tables.

Run from any directory. Generated values use the emulator's JSON spelling, so
its existing enum/range validators remain authoritative. Native device paths,
host key mappings and runtime-only/fallback settings are deliberately not copied.
"""
from pathlib import Path
import json
import re

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / 'src'
ids = {}
for file in SRC.rglob('*identifiers.h'):
    content = file.read_text(encoding='utf-8-sig')
    namespace = re.search(r'namespace\s+(\w+)', content)
    if namespace:
        for name, value in re.findall(r'(\w+)\s*=\s*"([^"]+)"', content):
            ids[namespace[1] + '::' + name] = value

enum_values = {}
for file in list(SRC.glob('nxemu-*/*enum_strings.cpp')) + list(SRC.glob('nxemu-core/settings/*.cpp')):
    content = file.read_text(encoding='utf-8-sig')
    for member, value in re.findall(r'case\s+([\w:]+)\s*:\s*return\s*"([^"]*)"', content):
        enum_values.setdefault(member.rsplit('::', 1)[0], {})[member.rsplit('::', 1)[1]] = value
enum_values['AppletMode'] = {'HLE': 'HLE', 'LLE': 'LLE'}

def split_args(body):
    return re.findall(r'"(?:\\.|[^"\\])*"|[^,]+', body)

options = {}
sources = [('nxemu-video', SRC/'nxemu-video/video_settings.cpp'),
           ('nxemu-cpu', SRC/'nxemu-cpu/cpu_settings.cpp'),
           ('nxemu-os', SRC/'nxemu-os/os_settings.cpp'),
           ('nxemu-loader', SRC/'nxemu-loader/loader_settings.cpp'),
           ('nxemu-input', SRC/'nxemu-input/input_settings.cpp')]
expressions = {'DefaultRendererBackend': 'RendererBackend::Vulkan',
               'kDefaultSkipReadbackWait': 'true', 'kRegionOfLanguage': '-1',
               'static_cast<int32_t>(ScalingFilter::Bilinear)': '1',
               'FsrSharpness::ToStored(80)': '40'}
numeric_choices = {'custom_scaling_filter': range(10), 'fsr_sharpening_slider': range(0,201,10),
                   'cas_sharpening_slider': range(0,101,5), 'downscaling_filter': range(2),
                   'region': range(-1,7), 'custom_rtc_offset': [-86400,-3600,0,3600,86400]}
for section, file in sources:
    text = file.read_text(encoding='utf-8-sig')
    for body in re.findall(r'\{\s*((?:NX\w+Setting::\w+)[^{}]+)\}', text):
        args = [s.strip() for s in split_args(body)]
        if not args or args[0] not in ids: continue
        identifier = ids[args[0]]
        pointer = next((i for i, arg in enumerate(args) if arg.startswith('&')), None)
        if pointer is None or pointer + 1 >= len(args): continue
        default = args[pointer + 1].split('//')[0].strip()
        if 'Setting::' in default: continue  # Per-game alias, exposed by its global option.
        default = expressions.get(default, default)
        default = re.sub(r'(?<=\d)[uUlL]+$', '', default)
        paths = args[1:pointer]
        if not paths or any(not p.startswith('"') for p in paths): continue
        path = '/'.join(json.loads(p).replace('\\', '/') for p in paths)
        if any(x in path.lower() for x in ('device_id', 'vulkan_device_order', 'sink_id', 'fullscreen_mode')): continue
        category = 'video' if section == 'nxemu-video' else 'cpu' if section == 'nxemu-cpu' else path.split('/')[0]
        if category not in ('video', 'cpu', 'audio', 'system', 'controller', 'loader'): category = 'advanced'
        kind, values = '', []
        if default in ('true', 'false'):
            kind, values = 'bool', ['true', 'false']
        elif re.fullmatch(r'-?\d+(?:\.\d+f?)?', default):
            kind = 'float' if '.' in default else 'int'
            if path.split('/')[-1] in numeric_choices: values = [str(i) for i in numeric_choices[path.split('/')[-1]]]
            elif 'vulkan_device' in path: values = [str(i) for i in range(16)]
            elif 'volume' in path: values = [str(i) for i in range(0,201,10)]
            elif 'Strength' in path: values = [str(i) for i in range(0,101,10)]
            elif 'speed_limit' in path: values = ['0','25','50','75','100','125','150','200','300','400','800','9999']
            elif 'user' in path: values = [str(i) for i in range(8)]
            elif 'seed' in path: values = ['0','1','42','1234']
            elif kind == 'float': values = ['0','0.1','0.2','0.5','0.75','1','1.25','1.5','2']
            else: values = [str(i) for i in range(0,33)] + ['50','60','75','100','120','144','165','200','240','500','1000']
            if default.rstrip('f') not in values: values.insert(0, default.rstrip('f'))
        elif '::' in default:
            etype = default.rsplit('::',1)[0]
            found = enum_values.get(etype, {})
            if not found: found = next((v for k,v in enum_values.items() if k.rsplit('::',1)[-1] == etype.rsplit('::',1)[-1]), {})
            if found:
                kind, values = 'enum', list(dict.fromkeys(v for k,v in found.items() if k not in ('MaxEnum','Count','Area')))
                if etype.endswith('CpuBackend'): values = ['Dynarmic']
        if not kind: continue
        if path.endswith('renderer_backend'): values = ['Vulkan']
        key = 'nxemu_' + section.replace('nxemu-', '') + '_' + path.replace('/', '_')
        label = path.split('/')[-1].replace('_',' ').strip().title()
        if re.search(r'player_(\d+)',path):
            port = int(re.search(r'player_(\d+)',path)[1])+1
            label = f'Port {port}: ' + '/'.join(path.split('/')[2:]).replace('_',' ')
        options[key] = (key, label, category, identifier, section, path, kind, '|'.join(values))

# The console language belongs to the core, outside the OS's persisted aliases.
languages = re.findall(r'"([^"]+)"', re.search(r'LanguageNames\[\]\s*=\s*\{([^}]+)',
    (SRC/'nxemu-core/settings/core_settings.cpp').read_text(encoding='utf-8-sig'))[1])
options['nxemu_language'] = ('nxemu_language','Console language','system','nxcore:SystemLanguageIndex','Core','ConsoleLanguage','string','|'.join(languages))
def add(key, label, category, identifier, section, path, kind, values):
    options[key] = (key, label, category, identifier, section, path, kind, '|'.join(map(str,values)))
add('nxemu_gpu_accuracy', 'GPU accuracy', 'video', ids['NXCoreSetting::SystemGpuAccuracy'],
    'accuracy', 'gpu', 'enum', ['Automatic','Normal','High','Extreme','Custom'])
add('nxemu_dma_accuracy', 'DMA accuracy (0 default, 1 unsafe, 2 safe)', 'video', ids['NXCoreSetting::SystemDmaAccuracy'],
    'accuracy', 'dma_accuracy', 'int', range(3))
accuracy = (SRC/'nxemu-core/settings/accuracy_settings.cpp').read_text(encoding='utf-8-sig')
for name, identifier in re.findall(r'\{GpuAccuracyFeature::\w+, "([^"]+)", NXCoreSetting::\w+, (NXCoreSetting::\w+)', accuracy):
    add('nxemu_gpu_custom_'+name, 'Custom GPU: '+name.replace('_',' '), 'video', ids[identifier],
        'accuracy', 'custom/'+name, 'bool', ['true','false'])
for port in range(8):
    add(f'nxemu_controller_{port+1}', f'Port {port+1} controller type', 'controller', '', 'nxemu-input',
        f'controller/player_{port}/ControllerType', 'enum', ['ProController','DualJoyconDetached','LeftJoycon','RightJoycon','Handheld','GameCube','Pokeball','NES','SNES','N64','SegaGenesis'])
lines = ['// Generated by generate_options.py; do not hand edit.', 'static constexpr OptionSpec generated_options[] = {']
for item in sorted(options.values()):
    lines.append('    {' + ', '.join(json.dumps(v) for v in item) + '},')
lines += ['};', '']
(Path(__file__).parent/'generated_options.h').write_text('\n'.join(lines), encoding='utf-8')
print(f'Generated {len(options)} persisted NxEmu options')
