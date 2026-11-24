#!/usr/bin/env python3
"""Compose the pinned GTOS Chromium desktop Browser source view.

Usage: compose_browser.py VIEW SDK_VIEW UPSTREAM GTOS_PLATFORM
       DESKTOP_IDENTITY BROWSER_CORE BROWSER_SDK RENDER_REGIONS [TLS_IDENTITY]

The four switches take `true` or `false`. A full desktop build enables all
four. TLS_IDENTITY, when supplied, identifies the qualified TLS view by
`root` and the SHA-256 of its platform manifest. Run in a private guard root.
"""

import hashlib
import importlib.util
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile


def load_platform(platform):
    spec = importlib.util.spec_from_file_location('gtos_platform', platform / 'apply.py')
    port = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(port)
    return port


def check_private_output(view, port, *origins):
    target = view.resolve()
    if port.candidate.under_shared(target):
        raise SystemExit('refusing to write a shared Chromium tree: ' + str(target))
    for path in origins:
        source = path.resolve(strict=True)
        if target == source or target in source.parents or source in target.parents:
            raise SystemExit('the output must be separate from its sources: ' + str(target))


def materialize_dawn_generators(view, full, port):
    # Python resolves the directory of a symlinked entry script before imports.
    # Dawn then sees modules outside its GN dependency list. Keep identical
    # script bytes inside the private view so that its input check still runs.
    generator = pathlib.Path('third_party/dawn/generator')
    scripts = sorted((full / generator).glob('*.py'))
    assert {'dawn_json_generator.py', 'generator_lib.py', 'webgpu_docs_utility.py'} <= {
        script.name for script in scripts}
    for script in scripts:
        rel = generator / script.name
        destination = port.private_target(view.resolve(), str(rel))
        original = script.read_bytes()
        assert destination.read_bytes() == original, rel
        if destination.is_symlink():
            temporary = destination.with_suffix('.materialized')
            with temporary.open('xb') as stream:
                stream.write(original)
            temporary.replace(destination)
        assert not destination.is_symlink() and destination.read_bytes() == original, rel
        print('BROWSER_GENERATOR_INPUT', rel, hashlib.sha256(original).hexdigest(), flush=True)


def materialize_typescript(view, prior, port):
    files = port.materialize_typescript(view, prior / port.TYPESCRIPT_LIBRARY)['files']
    print('BROWSER_TYPESCRIPT_INPUTS', len(files), files['tsc']['sha256'], flush=True)


def materialize_protoc_plugin(view, full, port):
    view = view.resolve(strict=True)
    rel = 'third_party/dom_distiller_js/protoc_plugins/json_values_converter.py'
    receipt = view / 'gtos-dom-distiller-plugin.json'
    assert not port.candidate.under_shared(view) and (view / '.gn').is_file()
    assert not receipt.is_symlink()
    original = (full / rel).read_bytes()
    digest = hashlib.sha256(original).hexdigest()
    assert digest == 'e0aaf17625975a05a9770cdf619fad458fe689a2662a8ba3205f4247e9278530'
    target = port.private_target(view, rel)
    if receipt.exists():
        assert target.resolve(strict=True) == target and target.read_bytes() == original
        assert target.stat().st_mode & 0o777 == 0o555
        assert json.loads(receipt.read_bytes()) == {
            'path': str(target), 'origin': str(full / rel), 'sha256': digest, 'bytes': len(original)}
        return
    assert target.is_symlink() and target.read_bytes() == original
    for name in ('plugin_protos.py', 'writer.py', 'types.py'):
        module = target.parent / 'util' / name
        assert module.read_bytes() == (full / rel).parent.joinpath('util', name).read_bytes()
    pending = target.with_suffix('.publishing')
    with pending.open('xb') as stream:
        stream.write(original)
    pending.chmod(0o555)
    pending.replace(target)
    assert target.resolve(strict=True) == target and target.read_bytes() == original
    assert not target.stat().st_mode & 0o222
    with receipt.open('x') as stream:
        json.dump({'path': str(target), 'origin': str(full / rel), 'sha256': digest,
                   'bytes': len(original)}, stream)
    receipt.chmod(0o444)
    print('BROWSER_PROTOC_PLUGIN', rel, len(original), digest, flush=True)


def materialize_protobuf_annotations(view, full, port):
    view = view.resolve(strict=True)
    assert not port.candidate.under_shared(view) and (view / '.gn').is_file()
    relative = 'third_party/protobuf/python/google/protobuf/descriptor_database.py'
    origin = full / relative
    original = origin.read_bytes()
    assert hashlib.sha256(original).hexdigest() == port.INPUTS[relative]
    target = port.private_target(view, relative)
    previous = target.read_bytes()
    receipt = view / 'gtos-protobuf-annotations.json'
    assert not receipt.exists() and not receipt.is_symlink()
    with tempfile.NamedTemporaryFile(prefix='protobuf-descriptor-', dir=view.parent / 'tmp',
                                     delete=False) as stream:
        candidate = pathlib.Path(stream.name)
        stream.write(original)
    patch = port.HERE / 'patches' / port.candidate.patch_name(relative)
    subprocess.run(['/usr/bin/patch', '--batch', '--forward', '--fuzz=0', '--no-backup-if-mismatch',
                    '--input', str(patch), str(candidate)], cwd=view, check=True)
    data = candidate.read_bytes()
    assert data != original and previous in (original, data)
    candidate.chmod(0o444)
    candidate.replace(target)
    assert target.resolve(strict=True) == target and target.read_bytes() == data
    assert origin.read_bytes() == original
    digest = hashlib.sha256(data).hexdigest()
    with receipt.open('x') as stream:
        json.dump({'path': str(target), 'origin': str(origin), 'origin_sha256': port.INPUTS[relative],
                   'patch_sha256': hashlib.sha256(patch.read_bytes()).hexdigest(),
                   'sha256': digest, 'bytes': len(data)}, stream)
    receipt.chmod(0o444)
    print('BROWSER_PROTOBUF_ANNOTATIONS', relative, len(data), digest, flush=True)


if len(sys.argv) == 1 or sys.argv[1] in ('-h', '--help'):
    print(__doc__)
    sys.exit(0 if len(sys.argv) > 1 else 2)

if sys.argv[1] == 'materialize-protoc':
    view, full, platform = map(pathlib.Path, sys.argv[2:])
    port = load_platform(platform)
    check_private_output(view, port, full, platform)
    materialize_protoc_plugin(view, full, port)
    materialize_protobuf_annotations(view, full, port)
    sys.exit(0)


if sys.argv[1] == 'materialize-dawn':
    view, full, platform = map(pathlib.Path, sys.argv[2:])
    port = load_platform(platform)
    check_private_output(view, port, full, platform)
    materialize_dawn_generators(view, full, port)
    sys.exit(0)

if sys.argv[1] == 'materialize-typescript':
    view, prior, platform = map(pathlib.Path, sys.argv[2:])
    port = load_platform(platform)
    check_private_output(view, port, prior, platform)
    materialize_typescript(view, prior, port)
    sys.exit(0)

if len(sys.argv) not in (9, 10) or set(sys.argv[5:9]) - {'true', 'false'}:
    raise SystemExit(__doc__)
view, prior, full = map(pathlib.Path, sys.argv[1:4])
platform = sys.argv[4]
desktop_identity = sys.argv[5] == 'true'
browser_core = sys.argv[6] == 'true'
browser_sdk = sys.argv[7] == 'true'
render_regions = sys.argv[8] == 'true'
matched_tls = json.loads(sys.argv[9]) if len(sys.argv) > 9 else None
if (not platform and (desktop_identity or browser_core or render_regions)
        or browser_sdk and not browser_core or matched_tls and not browser_sdk):
    raise SystemExit('the selected Browser options need the GTOS SDK and platform view')
platform_path = pathlib.Path(platform) if platform else pathlib.Path(__file__).resolve().parent
port = load_platform(platform_path)
check_private_output(view, port, prior, full, platform_path)
assert (full / 'chrome/BUILD.gn').is_file()
excluded = {'.git', '.codex-workspace', 'home', 'logs', 'out', 'tmp'}
view.mkdir()
reused = 0
supplied = 0
for entry in sorted(prior.iterdir()):
    if entry.name not in excluded and entry.exists():
        os.symlink(entry, view / entry.name)
        reused += 1
for entry in sorted(full.iterdir()):
    target = view / entry.name
    if entry.name not in excluded and not target.is_symlink() and entry.exists():
        os.symlink(entry, target)
        supplied += 1
if platform:
    platform = platform_path
    def replace(rel, expected, replacements):
        target = port.private_target(view.resolve(), rel)
        assert target.is_symlink(), rel
        data = target.read_bytes()
        assert hashlib.sha256(data).hexdigest() == expected, rel
        for old, new in replacements:
            assert data.count(old) == 1, (rel, old[:160], data.count(old))
            data = data.replace(old, new)
        target.unlink()
        with target.open('xb') as stream:
            stream.write(data)
        print('BROWSER_DESKTOP_GRAPH_INPUT', rel, hashlib.sha256(data).hexdigest(), flush=True)

    inputs = {name: digest for name, digest in port.INPUTS.items()
              if name.startswith('chrome/') or name == 'cc/trees/layer_tree_host_impl.cc'}
    if browser_core:
        inputs.update(port.BROWSER_CRASHPAD_INPUTS)
        inputs.update(port.BROWSER_PORTABILITY_INPUTS)
        if browser_sdk:
            inputs.update(port.BROWSER_SDK_INPUTS)
    for rel, expected in sorted(inputs.items()):
        target = port.private_target(view.resolve(), rel)
        assert target.is_symlink(), rel
        original = target.read_bytes()
        assert hashlib.sha256(original).hexdigest() == expected, rel
        target.unlink()
        with target.open('xb') as stream:
            stream.write(original)
        patch = platform / 'patches' / port.candidate.patch_name(rel)
        subprocess.run(['/usr/bin/patch', '--batch', '--fuzz=0', '--forward',
                        '--no-backup-if-mismatch', str(target), str(patch)],
                       cwd=view, check=True)
        print('BROWSER_PATCH', rel, hashlib.sha256(target.read_bytes()).hexdigest(), flush=True)
    if desktop_identity:
        # Evaluate the real desktop identity and onboarding graph in this view.
        # Account sign-in at runtime is still subject to Chromium's own policy.
        for rel, expected, old, new in (
            ('components/signin/features.gni',
             '478785602b0deb5fa82af30e47ce67cc0748bcff289db54fff781bacf5ef465c',
             b'enable_dice_support = is_linux || is_mac || is_win || is_fuchsia',
             b'enable_dice_support = is_linux || is_mac || is_win || is_fuchsia || is_gtos'),
            ('chrome/browser/ui/webui/intro/BUILD.gn',
             '61ec9b8fb42a3a2d8725a53aa82160ce9310c8ace67b3ed0de9c5ef2956145ba',
             b'if (is_win || is_mac || is_linux) {\n  source_set("intro")',
             b'if (is_win || is_mac || is_linux || is_gtos) {\n  source_set("intro")'),
            ('chrome/browser/resources/tab_search/BUILD.gn',
             'd95c7a591deb11e2d9ebdea7d957eec1714e133d5459371d9f49c7c44e170028',
             b'assert(is_linux || is_chromeos || is_win || is_mac)',
             b'assert(is_linux || is_chromeos || is_win || is_mac || is_gtos)'),
            ('chrome/browser/ui/webui/tab_search/BUILD.gn',
             '8ab4da120a739acc392b8270cc6ee944ed9612c17fca0c4e3c106850afcfa7e9',
             b'assert(is_linux || is_chromeos || is_win || is_mac)',
             b'assert(is_linux || is_chromeos || is_win || is_mac || is_gtos)'),
            ('chrome/browser/ui/webui/organizer_panel/BUILD.gn',
             'cb2dffb7d9f6cba646bebdedee27abc27f9df53c43bdf5c283ef6cecff228d33',
             b'assert(is_linux || is_chromeos || is_win || is_mac)',
             b'assert(is_linux || is_chromeos || is_win || is_mac || is_gtos)'),
        ):
            replace(rel, expected, [(old, new)])
    if browser_core:
        materialize_dawn_generators(view, full, port)
        materialize_typescript(view, prior, port)
        materialize_protoc_plugin(view, full, port)
        materialize_protobuf_annotations(view, full, port)
        if matched_tls:
            original_sdk = pathlib.Path(matched_tls['root'])
            state = (original_sdk / 'gtos-platform.json').read_bytes()
            assert hashlib.sha256(state).hexdigest() == matched_tls['sha256']
            additions = json.loads(state)['additions']
            # BoringSSL and the identity header must come from the same TLS SDK.
            for actual_path in ('build/config/gtos/include/process/identity_abi.h',
                                'third_party/boringssl/src/crypto/thread_gtos.cc'):
                checked, = [row for row in additions if row['path'] == actual_path]
                original = (original_sdk / actual_path).read_bytes()
                assert hashlib.sha256(original).hexdigest() == checked['sha256']
                target = port.private_target(view.resolve(), actual_path)
                assert target.is_symlink() and target.is_file()
                target.unlink()
                with target.open('xb') as stream:
                    stream.write(original)
                target.chmod(0o444)
                print('BROWSER_SDK_INPUT', actual_path, checked['sha256'], flush=True)
        rel = 'chrome/common/chrome_paths_gtos.cc'
        destination = port.private_target(view.resolve(), rel)
        data = (platform / port.ADDITIONS[rel]).read_bytes()
        assert hashlib.sha256(data).hexdigest() == port.ADDITION_SHA256[rel], rel
        with destination.open('xb') as stream:
            stream.write(data)
        print('BROWSER_SDK_INPUT', rel, port.ADDITION_SHA256[rel], flush=True)
        # Compose the platform-independent clipboard policy engine.
        replace('components/enterprise/buildflags/buildflags.gni',
                '7e68ca21ed93cd845737bb05fc701d3fb7f78a7745ab2d1dbc3924a6ec4517ee', [
                    (b'  enterprise_data_controls =\n      is_win || is_mac || is_linux || is_chromeos || is_android || is_ios\n',
                     b'  enterprise_data_controls =\n      is_win || is_mac || is_linux || is_chromeos || is_android || is_ios || is_gtos\n'),
                ])
        # These targets use shared desktop Views implementations.
        for rel, expected in (
            ('chrome/browser/ui/send_tab_to_self/BUILD.gn',
             'e93421aad25cdc95f1eddca76a9f4a936dbb2057ce9cbf3c8478c436abcb68c2'),
            ('chrome/browser/ui/views/send_tab_to_self/BUILD.gn',
             '0782c21855a2d91de27b9cdd09dfabbda14f64886f54b6c6996223ff340f87eb'),
            ('chrome/browser/ui/views/data_sharing/BUILD.gn',
             'dc74d778d4e9f9e8370e5805c148ba44902722fa80a5a80a8705df21fdd681cc'),
            ('chrome/browser/ui/qrcode_generator/BUILD.gn',
             'dd04cd60e6fef11e6d55357c191445567aead79f85451de2bf6812197bea70d2'),
            ('chrome/browser/ui/views/contextual_tasks/BUILD.gn',
             '5905f59f9de95508fac859a73297acd5f3ae5fb952ebe78a257656787c9a4534'),
            ('chrome/browser/ui/shared_highlighting/BUILD.gn',
             '41eff2283e6a51b0f2ca933bd221d8bab7ce322088eb206755095b75eddee83c'),
            ('chrome/browser/ui/animation/BUILD.gn',
             '0069bd5c04a6348653fd8eccfe4a433b9ac55175a65c2b857ccac39340d41f2f'),
            ('chrome/browser/ui/views/autofill/BUILD.gn',
             '57a171aea72d236cf16c6d6f1abfdc092e9a343aaa740e0b5cfce5e55a49c07f'),
            ('chrome/browser/ui/views/autofill/payments/BUILD.gn',
             'ce22811d30093688c050aebb3eeb2f6c0874f31b4b67dfcd47fc2233a3e02aee'),
            ('chrome/browser/ui/views/autofill/autofill_ai/BUILD.gn',
             '78fba338b9f8c323dbc6edf553bdd80d4879b06275b0537d1ec0c3d4342379ef'),
            ('chrome/browser/ui/views/autofill/one_time_tokens/BUILD.gn',
             'cd7690e4cfb3a1dd3ef1bda4a2cc0344690dc57c57b4f5c2184483d9bbd600a3'),
            ('chrome/browser/ui/views/autofill/popup/email_verifier/BUILD.gn',
             '893334e6a4fc1a72dbf979b41abc45ec4f55ad43fcc758f685346eedc719a4c3'),
            ('chrome/browser/ui/views/relaunch_notification/BUILD.gn',
             '17f4595d3ad49667579b05dbab6fc03c8a1e837afe21fd317ced1ff4533a80b0'),
        ):
            replace(rel, expected, [
                (b'assert(is_win || is_mac || is_linux || is_chromeos)',
                 b'assert(is_win || is_mac || is_linux || is_chromeos || is_gtos)'),
            ])
        # Python resolves the script directory for imports. Keep the TypeScript
        # validators next to the GN source root they are validating.
        for file in ('ts_library.py', 'validate_tsconfig.py', 'path_utils.py'):
            rel = 'tools/typescript/' + file
            target = port.private_target(view.resolve(), rel)
            assert target.is_symlink(), rel
            data = target.read_bytes()
            target.unlink()
            with target.open('xb') as stream:
                stream.write(data)
            print('BROWSER_LAYOUT_INPUT', rel, hashlib.sha256(data).hexdigest(), flush=True)
        if not browser_sdk:
            replace('chrome/BUILD.gn', port.BROWSER_SDK_INPUTS['chrome/BUILD.gn'], [
                (b'    if (is_linux || is_chromeos) {\n      sources += [\n        "app/chrome_dll_resource.h",',
                 b'    if (is_linux || is_chromeos || is_gtos) {\n      sources += [\n        "app/chrome_dll_resource.h",'),
                (b'      public_deps = [\n        # Needs to be public for installer to consume files from\n        # linux_cros_extra_data.\n        ":linux_cros_extra_data",\n        "//chrome/common:buildflags",\n      ]\n\n      data_deps += [ "//components/crash/core/app:chrome_crashpad_handler" ]',
                 b'      public_deps = [ "//chrome/common:buildflags" ]\n      if (!is_gtos) {\n        # Expose the Linux and ChromeOS installer inputs.\n        public_deps += [ ":linux_cros_extra_data" ]\n        data_deps += [ "//components/crash/core/app:chrome_crashpad_handler" ]\n      }'),
            ])
            replace('chrome/app/chrome_main.cc', port.BROWSER_SDK_INPUTS['chrome/app/chrome_main.cc'], [
                (b'#elif BUILDFLAG(IS_POSIX)\nextern "C" {',
                 b'#elif BUILDFLAG(IS_POSIX) || BUILDFLAG(IS_GTOS)\nextern "C" {'),
                (b'#elif BUILDFLAG(IS_POSIX)\nint ChromeMain(',
                 b'#elif BUILDFLAG(IS_POSIX) || BUILDFLAG(IS_GTOS)\nint ChromeMain('),
            ])
        replace('chrome/utility/BUILD.gn',
                'd87297c3d6f9e2fe32e029cb01e97db9e5644277fb5a3ab611ad3be6515497f2', [
            (b'      "//services/proxy_resolver:lib",\n      "//services/screen_ai",\n    ]',
             b'      "//services/proxy_resolver:lib",\n    ]\n    if (enable_screen_ai_service) {\n      deps += [ "//services/screen_ai" ]\n    }'),
        ])
        replace('chrome/utility/services.cc',
                'b2a5353549137293c1a0b6143e544cadd15e647a3a7d75af637fa2aa15e22a10', [
            (b'#include "services/screen_ai/public/mojom/screen_ai_factory.mojom.h"  // nogncheck\n#include "services/screen_ai/screen_ai_service_impl.h"  // nogncheck',
             b'#include "services/screen_ai/buildflags/buildflags.h"\n#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n#include "services/screen_ai/public/mojom/screen_ai_factory.mojom.h"\n#include "services/screen_ai/screen_ai_service_impl.h"\n#endif'),
            (b'auto RunScreenAIServiceFactory(\n    mojo::PendingReceiver<screen_ai::mojom::ScreenAIServiceFactory> receiver) {\n  return std::make_unique<screen_ai::ScreenAIService>(std::move(receiver));\n}',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\nauto RunScreenAIServiceFactory(\n    mojo::PendingReceiver<screen_ai::mojom::ScreenAIServiceFactory> receiver) {\n  return std::make_unique<screen_ai::ScreenAIService>(std::move(receiver));\n}\n#endif'),
            (b'  services.Add(RunScreenAIServiceFactory);',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n  services.Add(RunScreenAIServiceFactory);\n#endif'),
        ])
        replace('components/record_replay/content/renderer/BUILD.gn',
                '3c7c490b360687e840b535519bd4a76c71d31f9a6de7cbc9a69389f56a2a5f1f', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_gtos)'),
        ])
        replace('services/screen_ai/public/mojom/BUILD.gn',
                '6c30b257cf05f6dcf4b3bb295b14ea8723e44f9b293aed3547cc801348e3cc9b', [
            (b'import("//services/screen_ai/buildflags/features.gni")\n\nassert(enable_screen_ai_service)',
             b'\n# Clients use these wire types even without the Screen AI backend.'),
        ])
        replace('chrome/browser/ui/commerce/BUILD.gn',
                '1379797b482b9a7203413ba6b7e8e8c15d354ff7ddce192a167c946c76c3054f', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_gtos)'),
        ])
        replace('chrome/browser/ui/views/location_bar/BUILD.gn',
                'b8a1d3b2ed17128f039d58d3363ebf0338e216bf768989a46885aac3807975cd', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_gtos)'),
        ])
        replace('chrome/browser/ui/prefs/BUILD.gn',
                '61515c194dd19de64d932f8188093e69c71e3ff229ccc20dbf366a678b535005', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
        ])
        replace('chrome/browser/ui/webui/safe_browsing/BUILD.gn',
                '8f92a249e03d57d0c7a80a4f6a68f268e204fc96e1d402b60fe86ffab2553bef', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
        ])
        replace('chrome/app/BUILD.gn',
                '3fe032d3b1a7bfca6fca107759d94759a1d9897f257ef37a5ee80513bee46da3', [
            (b'if (is_posix) {\n  # Header-only target',
             b'if (is_posix || is_gtos) {\n  # Header-only target'),
        ])
        replace('components/enterprise/connectors/core/BUILD.gn',
                'f938f76d554b43d789248d821209757884b27bc275e29fcbe28a7220e8cef251', [
            (b'import("//components/enterprise/buildflags/buildflags.gni")',
             b'import("//components/enterprise/buildflags/buildflags.gni")\n'
             b'import("//components/safe_browsing/buildflags.gni")'),
            (b'if (enterprise_cloud_content_analysis || is_android) {\n'
             b'  source_set("cloud_content_scanning")',
             b'if (enterprise_cloud_content_analysis || is_android ||\n'
             b'    (is_gtos && safe_browsing_mode != 0)) {\n'
             b'  source_set("cloud_content_scanning")'),
        ])
        replace('chrome/browser/ui/views/profiles/BUILD.gn',
                'c0c8c013fe8be220d0e3cdb8cce56ea7550c75543d63628ac515bb4d4a5353af', [
            (b'if (is_win || is_mac || is_linux || is_chromeos) {\n'
             b'  source_set("profile_menu_coordinator")',
             b'if (is_win || is_mac || is_linux || is_chromeos || is_gtos) {\n'
             b'  source_set("profile_menu_coordinator")'),
            (b'if (is_win || is_mac || is_linux) {\n  source_set("profile_menu_view")',
             b'if (is_win || is_mac || is_linux || is_gtos) {\n  source_set("profile_menu_view")'),
        ])
        replace('chrome/browser/ui/views/BUILD.gn',
                'af0bfa13a93114893b05b9d840c423c4808df47895ab818e21809e704d41db5f', [
            (b'if (is_win || is_mac || is_linux || is_chromeos) {\n'
             b'  source_set("close_bubble_on_tab_activation_helper")',
             b'if (is_win || is_mac || is_linux || is_chromeos || is_gtos) {\n'
             b'  source_set("close_bubble_on_tab_activation_helper")'),
        ])
        replace('chrome/browser/pdf/BUILD.gn',
                'a75c3b90143e3d553a9e230f9b407556d13032fa6ac35b351054937be6706028', [
            (b'        "//chrome/browser/permissions",\n'
             b'        "//chrome/browser/screen_ai:screen_ai_install_state",\n'
             b'        "//chrome/browser/screen_ai:screen_ai_service_router_factory",\n'
             b'        "//chrome/browser/ui:browser_manager_service",\n'
             b'        "//services/screen_ai/public/cpp:utilities",\n'
             b'        "//ui/accessibility:test_support",\n      ]',
             b'        "//chrome/browser/permissions",\n'
             b'        "//chrome/browser/ui:browser_manager_service",\n'
             b'        "//services/screen_ai/buildflags",\n'
             b'        "//ui/accessibility:test_support",\n      ]\n'
             b'      if (enable_screen_ai_service) {\n        deps += [\n'
             b'          "//chrome/browser/screen_ai:screen_ai_install_state",\n'
             b'          "//chrome/browser/screen_ai:screen_ai_service_router_factory",\n'
             b'          "//services/screen_ai/public/cpp:utilities",\n'
             b'        ]\n      }'),
        ])
        replace('chrome/browser/image_editor/BUILD.gn',
                '41454bfe5fa12e2cf1d25315e0b00a72cd707ae22c37b38c3992fa4f599340e8', [
            (b'assert(is_chromeos || is_linux || is_mac || is_win,',
             b'assert(is_chromeos || is_linux || is_mac || is_win || (is_gtos && use_aura),'),
        ])
        replace('chrome/browser/ui/hung_renderer/BUILD.gn',
                'bed605de4491b2d2e3261cb4a4b512de8f7404031516a0ec42ccffc2f6a1cf4f', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_gtos)'),
        ])
        for subdirectory, expected in (
                ('', '28664dace1567b0f222f3b5fe70422656a61cb16cbf16aab59ddf662bb82f4ea'),
                ('camera_preview/', '6b902e56a327420211850ea4f492a77e0f6765769a7926ddd3f17499ee8efbbb'),
                ('mic_preview/', '0a9117d53b5b238fa45d0f7b93a714ca30685ca46be1657cf2611f94f69a8109')):
            replace('chrome/browser/ui/views/media_preview/' + subdirectory + 'BUILD.gn', expected, [
                (b'assert(is_win || is_mac || is_linux)',
                 b'assert(is_win || is_mac || is_linux || is_gtos)'),
            ])
        read_anything = 'chrome/browser/ui/webui/side_panel/read_anything/'
        replace(read_anything + 'BUILD.gn',
                'c7e0046480ebce019e79fd0ef4a3b3dec365e829a6f3861bc7c1981093340c21', [
            (b'assert(!is_android)',
             b'import("//services/screen_ai/buildflags/features.gni")\n\nassert(!is_android)'),
            (b'    "//chrome/browser/screen_ai:screen_ai_service_router_factory",\n', b''),
            (b'    "//pdf:features",\n    "//ui/strings",',
             b'    "//pdf:features",\n    "//services/screen_ai/buildflags",\n    "//ui/strings",'),
            (b'  if (is_chromeos) {\n    public_deps',
             b'  if (enable_screen_ai_service) {\n'
             b'    deps += [ "//chrome/browser/screen_ai:screen_ai_service_router_factory" ]\n'
             b'  }\n\n  if (is_chromeos) {\n    public_deps'),
        ])
        replace(read_anything + 'read_anything_untrusted_page_handler.cc',
                '04cd80c26c7106e40b46056a4765e95ff552d63826196124e31cd81aa3310d84', [
            (b'#include "chrome/browser/screen_ai/screen_ai_service_router.h"\n'
             b'#include "chrome/browser/screen_ai/screen_ai_service_router_factory.h"\n',
             b'#include "services/screen_ai/buildflags/buildflags.h"\n'
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'#include "chrome/browser/screen_ai/screen_ai_service_router.h"\n'
             b'#include "chrome/browser/screen_ai/screen_ai_service_router_factory.h"\n#endif\n'),
            (b'  if (use_screen_ai_service_) {\n    screen_ai::ScreenAIServiceRouterFactory',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'  if (use_screen_ai_service_) {\n    screen_ai::ScreenAIServiceRouterFactory'),
            (b'                weak_factory_.GetWeakPtr()));\n  }\n\n'
             b'  if (features::IsReadAnythingWithReadabilityEnabled()',
             b'                weak_factory_.GetWeakPtr()));\n  }\n#else\n'
             b'  static_cast<void>(use_screen_ai_service_);\n#endif\n\n'
             b'  if (features::IsReadAnythingWithReadabilityEnabled()'),
        ])
        replace('chrome/browser/accessibility/tree_fixing/BUILD.gn',
                'cbdae152d6535e30036ede2bc2917610d9d8a8bb33eaa3b016aa55d025552e76', [
            (b'import("//build/buildflag_header.gni")',
             b'import("//build/buildflag_header.gni")\nimport("//services/screen_ai/buildflags/features.gni")'),
            (b'    "ax_tree_fixing_services_router_factory.h",\n  ]\n\n  deps',
             b'    "ax_tree_fixing_services_router_factory.h",\n  ]\n\n'
             b'  public_deps = [ "//services/screen_ai/buildflags" ]\n\n  deps'),
            (b'    "internal/ax_tree_fixing_screen_ai_service.cc",\n'
             b'    "internal/ax_tree_fixing_screen_ai_service.h",\n', b''),
            (b'    "//chrome/browser/screen_ai:screen_ai_service_router_factory",\n', b''),
            (b'    "//services/screen_ai/public/mojom",\n  ]\n}',
             b'  ]\n  if (enable_screen_ai_service) {\n'
             b'    sources += [\n'
             b'      "internal/ax_tree_fixing_screen_ai_service.cc",\n'
             b'      "internal/ax_tree_fixing_screen_ai_service.h",\n'
             b'    ]\n    deps += [\n'
             b'      "//chrome/browser/screen_ai:screen_ai_service_router_factory",\n'
             b'      "//services/screen_ai/public/mojom",\n'
             b'    ]\n  }\n}'),
        ])
        replace('chrome/browser/accessibility/tree_fixing/ax_tree_fixing_services_router.h',
                'e5905dd229b2f140d14c753489b04a345101f9c253594fbe94c0df891768b5f1', [
            (b'#include "chrome/browser/accessibility/tree_fixing/internal/ax_tree_fixing_screen_ai_service.h"\n', b''),
            (b'#include "content/public/browser/web_contents_observer.h"\n',
             b'#include "content/public/browser/web_contents_observer.h"\n'
             b'#include "services/screen_ai/buildflags/buildflags.h"\n'),
            (b'#if BUILDFLAG(IS_CHROMEOS)\n#include "base/callback_list.h"',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'#include "chrome/browser/accessibility/tree_fixing/internal/ax_tree_fixing_screen_ai_service.h"\n'
             b'#endif\n\n#if BUILDFLAG(IS_CHROMEOS)\n#include "base/callback_list.h"'),
            (b'      public AXTreeFixingScreenAIService::MainNodeIdentificationDelegate,\n',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'      public AXTreeFixingScreenAIService::MainNodeIdentificationDelegate,\n#endif\n'),
            (b'    void TryIdentifyMainNode();\n',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n    void TryIdentifyMainNode();\n'),
            (b'                              ui::AXNodeID node_id);\n',
             b'                              ui::AXNodeID node_id);\n'
             b'    uint32_t retry_attempts_ = 0;\n#endif\n'),
            (b'\n    uint32_t retry_attempts_ = 0;\n    raw_ptr',
             b'\n    raw_ptr'),
            (b'  // AXTreeFixingScreenAIService::MainNodeIdentificationDelegate overrides:\n',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'  // AXTreeFixingScreenAIService::MainNodeIdentificationDelegate overrides:\n'),
            (b'  // AXTreeFixingOptimizationGuideService::HeadingsIdentificationDelegate\n',
             b'#endif\n\n  // AXTreeFixingOptimizationGuideService::HeadingsIdentificationDelegate\n'),
            (b'  // ScreenAI related objects: service instance, and a list of callbacks/ids.\n',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'  // ScreenAI related objects: service instance, and a list of callbacks/ids.\n'),
            (b'  std::queue<QueuedScreenAIRequest> screen_ai_request_queue_;\n',
             b'  std::queue<QueuedScreenAIRequest> screen_ai_request_queue_;\n#endif\n'),
        ])
        replace('chrome/browser/accessibility/tree_fixing/ax_tree_fixing_services_router.cc',
                'cf3658233e20546e032a196788eab3f7d625357bac2b42856c12df7569b83a76', [
            (b'#include "chrome/browser/accessibility/tree_fixing/internal/ax_tree_fixing_screen_ai_service.h"\n', b''),
            (b'  retry_attempts_ = 0;\n  TryIdentifyMainNode();\n',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'  retry_attempts_ = 0;\n  TryIdentifyMainNode();\n#endif\n'),
            (b'void AXTreeFixingServicesRouter::AXTreeFixingWebContentsObserver::\n    TryIdentifyMainNode()',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'void AXTreeFixingServicesRouter::AXTreeFixingWebContentsObserver::\n    TryIdentifyMainNode()'),
            (b'void AXTreeFixingServicesRouter::AXTreeFixingWebContentsObserver::\n    OnHeadingsIdentified',
             b'#endif\n\nvoid AXTreeFixingServicesRouter::AXTreeFixingWebContentsObserver::\n'
             b'    OnHeadingsIdentified'),
            (b'    MainNodeIdentificationCallback callback) {\n  // This should never be called',
             b'    MainNodeIdentificationCallback callback) {\n'
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n  // This should never be called'),
            (b'  MakeMainNodeRequestToScreenAI(ax_tree, std::move(callback));\n  return true;\n}',
             b'  MakeMainNodeRequestToScreenAI(ax_tree, std::move(callback));\n  return true;\n'
             b'#else\n  return false;\n#endif\n}'),
            (b'void AXTreeFixingServicesRouter::MakeMainNodeRequestToScreenAI(',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'void AXTreeFixingServicesRouter::MakeMainNodeRequestToScreenAI('),
            (b'void AXTreeFixingServicesRouter::IdentifyHeadings(',
             b'#endif\n\nvoid AXTreeFixingServicesRouter::IdentifyHeadings('),
        ])
        replace('chrome/browser/BUILD.gn',
                '42332ce00bcfae2c6f57eea25149cb873334a2f65238e96c2572949950c714d4', [
            (b'source_set("shell_integration") {\n  sources = [ "shell_integration.h" ]',
             b'source_set("shell_integration") {\n  sources = [ "shell_integration.h" ]\n  if (is_gtos) {\n    sources += [ "shell_integration_gtos.cc" ]\n  }'),
            # App Home manages OS-installed apps and launch-on-login. The
            # native browser core and profile services do not require it.
            (b'        "//chrome/browser/ui/webui/app_home",\n        "//chrome/browser/ui/webui/app_home:impl",\n        "//chrome/browser/ui/webui/signin:profile_impl",\n      ]',
             b'        "//chrome/browser/ui/webui/signin:profile_impl",\n      ]\n      if (!is_gtos) {\n        deps += [\n          "//chrome/browser/ui/webui/app_home",\n          "//chrome/browser/ui/webui/app_home:impl",\n        ]\n      }'),
            (b'      "//chrome/browser/record_replay:impl",\n      "//chrome/browser/screen_ai:screen_ai_service_router_factory",\n',
             b'      "//chrome/browser/record_replay:impl",\n'),
            (b'      "//ui/web_dialogs",\n    ]\n\n    if (is_win || is_chromeos) {\n      deps += [ "//chrome/browser/ui/webui/signin:inline_login_impl" ]',
             b'      "//ui/web_dialogs",\n    ]\n\n    if (enable_screen_ai_service) {\n      deps += [ "//chrome/browser/screen_ai:screen_ai_service_router_factory" ]\n    }\n\n    if (is_win || is_chromeos) {\n      deps += [ "//chrome/browser/ui/webui/signin:inline_login_impl" ]'),
        ])
        replace('chrome/browser/profiles/chrome_browser_main_extra_parts_profiles.cc',
                '14095a24209d175c922f860d30537ebde31112db7508fa4fbda3515b10481608', [
            (b'#include "build/build_config.h"\n',
             b'#include "build/build_config.h"\n#include "services/screen_ai/buildflags/buildflags.h"\n'),
            (b'#include "chrome/browser/accessibility/ax_main_node_annotator_controller_factory.h"\n',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n#include "chrome/browser/accessibility/ax_main_node_annotator_controller_factory.h"\n#endif\n'),
            (b'#include "chrome/browser/screen_ai/screen_ai_service_router_factory.h"\n',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n#include "chrome/browser/screen_ai/screen_ai_service_router_factory.h"\n#endif\n'),
            (b'  SafetyHubHatsServiceFactory::GetInstance();\n  if (features::IsMainNodeAnnotationsEnabled()) {',
             b'  SafetyHubHatsServiceFactory::GetInstance();\n#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n  if (features::IsMainNodeAnnotationsEnabled()) {'),
            (b'  screen_ai::ScreenAIServiceRouterFactory::EnsureFactoryBuilt();\n#endif\n',
             b'  screen_ai::ScreenAIServiceRouterFactory::EnsureFactoryBuilt();\n#endif\n#endif\n'),
        ])
        replace('chrome/browser/profiles/BUILD.gn',
                '43c31f5889d77121e34bf6cd03df8f1ea159fce5231bc3978c48a72c5232a02c', [
            (b'import("//extensions/buildflags/buildflags.gni")\n',
             b'import("//extensions/buildflags/buildflags.gni")\nimport("//services/screen_ai/buildflags/features.gni")\n'),
            (b'      "//chrome/browser/screen_ai:screen_ai_service_router_factory",\n', b''),
            (b'      "//chrome/browser/web_applications/isolated_web_apps/window_management",\n    ]\n  }\n  if (!is_android && !is_chromeos) {',
             b'      "//chrome/browser/web_applications/isolated_web_apps/window_management",\n'
             b'      "//services/screen_ai/buildflags",\n    ]\n'
             b'    if (enable_screen_ai_service) {\n'
             b'      deps += [ "//chrome/browser/screen_ai:screen_ai_service_router_factory" ]\n'
             b'    }\n  }\n  if (!is_android && !is_chromeos) {'),
        ])
        replace('chrome/browser/accessibility/BUILD.gn',
                'a157c787825eaca452fbc878aaefecef67791a0c08cab303a01ae39efd869750', [
            (b'      "ax_main_node_annotator_controller.h",\n      "ax_main_node_annotator_controller_factory.h",\n', b''),
            (b'      "//chrome/browser/screen_ai:screen_ai_install_state",\n', b''),
            (b'  if (enable_extensions && is_chromeos) {\n    public += [ "accessibility_extension_api_ash.h" ]\n  }',
             b'  if (enable_extensions && is_chromeos) {\n    public += [ "accessibility_extension_api_ash.h" ]\n  }\n'
             b'\n  if (enable_screen_ai_service) {\n    public += [\n'
             b'      "ax_main_node_annotator_controller.h",\n'
             b'      "ax_main_node_annotator_controller_factory.h",\n    ]\n  }'),
            (b'      "//ui/accessibility/platform",\n    ]\n  }\n\n  if (is_chromeos) {',
             b'      "//ui/accessibility/platform",\n    ]\n  }\n\n'
             b'  if (enable_screen_ai_service) {\n'
             b'    public_deps += [ "//chrome/browser/screen_ai:screen_ai_install_state" ]\n  }\n\n'
             b'  if (is_chromeos) {'),
            (b'      "ax_main_node_annotator_controller.cc",\n      "ax_main_node_annotator_controller_factory.cc",\n', b''),
            (b'      "//chrome/browser/on_device_translation",\n      "//chrome/browser/screen_ai:screen_ai_service_router_factory",\n',
             b''),
            (b'      "//components/on_device_translation",\n', b''),
            (b'  if (!is_android && !is_chromeos) {\n    sources += [ "soda_installer_impl.cc" ]',
             b'  if (enable_screen_ai_service) {\n    sources += [\n'
             b'      "ax_main_node_annotator_controller.cc",\n'
             b'      "ax_main_node_annotator_controller_factory.cc",\n    ]\n'
             b'    deps += [ "//chrome/browser/screen_ai:screen_ai_service_router_factory" ]\n  }\n'
             b'\n  if (!is_android && !is_chromeos) {\n    sources += [ "soda_installer_impl.cc" ]'),
            (b'      "ax_main_node_annotator_controller_browsertest.cc",\n'
             b'      "canvas_accessibility_browsertest.cc",\n', b''),
            (b'    deps += [\n      "//chrome/browser/screen_ai:screen_ai_service_router_factory",\n'
             b'      "//chrome/browser/ui/views/frame:browser_view_header",\n'
             b'      "//services/screen_ai/public/cpp:utilities",\n    ]',
             b'    deps += [ "//chrome/browser/ui/views/frame:browser_view_header" ]\n'
             b'    if (enable_screen_ai_service) {\n      sources += [\n'
             b'        "ax_main_node_annotator_controller_browsertest.cc",\n'
             b'        "canvas_accessibility_browsertest.cc",\n      ]\n'
             b'      deps += [\n        "//chrome/browser/screen_ai:screen_ai_service_router_factory",\n'
             b'        "//services/screen_ai/public/cpp:utilities",\n      ]\n    }'),
        ])
        replace('chrome/browser/accessibility/live_caption/BUILD.gn',
                '670972081125b83493dead317269604b65ed95231341eb6af7a904eb0b95a91b', [
            (b'assert(!is_android)',
             b'import("//components/on_device_translation/buildflags/features.gni")\n'
             b'import("//services/screen_ai/buildflags/features.gni")\n\nassert(!is_android)'),
            (b'    "//chrome/browser/on_device_translation",\n'
             b'    "//chrome/browser/screen_ai:screen_ai_service_router_factory",\n', b''),
            (b'    "//components/live_caption:live_translate",\n    "//components/on_device_translation",\n    "//components/pref_registry",',
             b'    "//components/live_caption:live_translate",\n    "//components/on_device_translation/buildflags",\n    "//components/pref_registry",'),
            (b'  if (!is_linux || target_cpu != "arm64") {',
             b'  if (enable_on_device_translation && (!is_linux || target_cpu != "arm64")) {'),
            (b'    "//components/on_device_translation",\n    "//components/soda:constants",\n'
             b'    "//content/test:test_support",\n    "//testing/gtest",\n  ]\n}\n\nsource_set("test_support") {',
             b'    "//components/soda:constants",\n    "//content/test:test_support",\n'
             b'    "//testing/gtest",\n  ]\n  if (enable_on_device_translation) {\n'
             b'    deps += [ "//components/on_device_translation" ]\n  }\n}\n\nsource_set("test_support") {'),
            (b'  if (is_chromeos) {\n    deps += [ "//chrome/browser/ash/accessibility" ]',
             b'  if (enable_screen_ai_service) {\n'
             b'    deps += [ "//chrome/browser/screen_ai:screen_ai_service_router_factory" ]\n  }\n'
             b'\n  if (enable_on_device_translation) {\n'
             b'    deps += [\n      "//chrome/browser/on_device_translation",\n'
             b'      "//components/on_device_translation",\n    ]\n  }\n'
             b'\n  if (is_chromeos) {\n    deps += [ "//chrome/browser/ash/accessibility" ]'),
        ])
        replace('chrome/browser/accessibility/live_caption/live_translate_controller_factory.cc',
                'c45285cad771e0346960714d89c055be67fd381ae2a19956fe1a9f61a6964ec7', [
            (b'#include "chrome/browser/on_device_translation/service_controller_manager_factory.h"\n', b''),
            (b'#include "components/live_caption/translation_dispatcher_on_device.h"\n'
             b'#include "components/on_device_translation/buildflags/buildflags.h"\n',
             b'#include "components/on_device_translation/buildflags/buildflags.h"\n'
             b'#include "google_apis/google_api_keys.h"\n\n#if BUILDFLAG(ENABLE_ON_DEVICE_TRANSLATION)\n'
             b'#include "components/live_caption/translation_dispatcher_on_device.h"\n'),
            (b'#include "components/on_device_translation/service_controller_manager.h"\n'
             b'#include "google_apis/google_api_keys.h"', b'#endif'),
            (b'  // Only set on_device_dispatcher', b'#if BUILDFLAG(ENABLE_ON_DEVICE_TRANSLATION)\n  // Only set on_device_dispatcher'),
            (b'  google_api_dispatcher =', b'#endif\n  google_api_dispatcher ='),
        ])
        replace('chrome/browser/profiles/profile_impl.cc',
                'e887443652d48563145855e2c525426aa44ccd1dc1023a7e1068fa4c092f06eb', [
            (b'#include "build/build_config.h"\n',
             b'#include "build/build_config.h"\n#include "services/screen_ai/buildflags/buildflags.h"\n'),
            (b'#include "chrome/browser/accessibility/ax_main_node_annotator_controller_factory.h"\n',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n#include "chrome/browser/accessibility/ax_main_node_annotator_controller_factory.h"\n#endif\n'),
            (b'  if (features::IsMainNodeAnnotationsEnabled()) {\n    screen_ai::AXMainNodeAnnotatorControllerFactory::GetForProfile(this);\n  }',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n  if (features::IsMainNodeAnnotationsEnabled()) {\n'
             b'    screen_ai::AXMainNodeAnnotatorControllerFactory::GetForProfile(this);\n  }\n#endif'),
        ])
        replace('chrome/browser/enterprise/BUILD.gn',
                '359affd09031ccf8bf3e3e46ca18f07c8e2450d2012e17030a0edcd7f02a7e3a', [
            (b'    "encryption/cache_encryption_provider_impl.h",\n', b''),
            (b'    "//components/enterprise/data_protection",\n    "//components/enterprise/encryption/cache",\n',
             b'    "//components/enterprise/data_protection",\n'),
            (b'  if (safe_browsing_mode != 0) {\n    public_deps += [',
             b'  if (enterprise_cache_encryption) {\n'
             b'    public += [ "encryption/cache_encryption_provider_impl.h" ]\n'
             b'    public_deps += [ "//components/enterprise/encryption/cache" ]\n  }\n'
             b'\n  if (safe_browsing_mode != 0) {\n    public_deps += ['),
            (b'    "encryption/cache_encryption_provider_impl.cc",\n', b''),
            (b'    "//components/enterprise/device_trust/core/signals",\n    "//components/enterprise/encryption/cache",\n',
             b'    "//components/enterprise/device_trust/core/signals",\n'),
            (b'  if (is_android) {\n    sources += [\n      "connectors/device_trust/signals/android/signals_service_factory_android.cc",',
             b'  if (enterprise_cache_encryption) {\n'
             b'    sources += [ "encryption/cache_encryption_provider_impl.cc" ]\n'
             b'    deps += [ "//components/enterprise/encryption/cache" ]\n  }\n'
             b'\n  if (is_android) {\n    sources += [\n      "connectors/device_trust/signals/android/signals_service_factory_android.cc",'),
        ])
        replace('chrome/browser/ui/webui/BUILD.gn',
                '797a4eca56816ef660d5c6d771721750763e77f47bebe98762cc64e530cf52cb', [
            (b'if (is_win || is_mac || is_linux) {\n  source_set("profile_helper")',
             b'if (is_win || is_mac || is_linux || is_gtos) {\n  source_set("profile_helper")'),
            (b'      deps += [\n        "//chrome/browser/ui/webui/app_home",\n        "//chrome/browser/ui/webui/default_browser:default_browser_modal",\n      ]',
             b'      deps += [ "//chrome/browser/ui/webui/default_browser:default_browser_modal" ]\n      if (!is_gtos) {\n        deps += [ "//chrome/browser/ui/webui/app_home" ]\n      }'),
            (b'  if (!is_chromeos && !is_android) {\n    deps += [ "//chrome/browser/ui/webui/app_home" ]',
             b'  if (!is_chromeos && !is_android && !is_gtos) {\n    deps += [ "//chrome/browser/ui/webui/app_home" ]'),
        ])
        replace('chrome/browser/ui/webui/chrome_web_ui_configs.cc',
                'adb13c29f5a9136bfd93c0d550fc8ef39464ad329df649bfa3b684d09c059510', [
            (b'#if !BUILDFLAG(IS_CHROMEOS)\n#include "chrome/browser/ui/webui/app_home/app_home_ui.h"\n#endif  // !BUILDFLAG(IS_CHROMEOS)',
             b'#if !BUILDFLAG(IS_CHROMEOS) && !BUILDFLAG(IS_GTOS)\n#include "chrome/browser/ui/webui/app_home/app_home_ui.h"\n#endif'),
            (b'#if !BUILDFLAG(IS_CHROMEOS)\n  map.AddWebUIConfig(std::make_unique<AppHomeUIConfig>());\n#endif  // !BUILDFLAG(IS_CHROMEOS)',
             b'#if !BUILDFLAG(IS_CHROMEOS) && !BUILDFLAG(IS_GTOS)\n  map.AddWebUIConfig(std::make_unique<AppHomeUIConfig>());\n#endif'),
        ])
        replace('chrome/browser/ui/startup/default_browser_prompt/BUILD.gn',
                '3e23e6aa4d5cc4e026e85dfa9cb0810bdca0f7563437fe7b7e24ca43193987f8', [
            (b'assert(is_win || is_mac || is_linux,',
             b'assert(is_win || is_mac || is_linux || is_gtos,'),
        ])
        replace('chrome/browser/record_replay/BUILD.gn',
                '275b80283f8e84c64ea9b8b709cbcbf7ebba1b66820c43b928009a8d5dcf0947', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_gtos)'),
        ])
        replace('chrome/browser/manta/BUILD.gn',
                'c1978a79c48fdc18ff44056c5892256c7af0b7c1536026efa763be03387c07d7', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
        ])
        replace('chrome/browser/ui/contextual_search/BUILD.gn',
                '32c21be38ba975f19a4ea36b83119ad21f77f6740b26fc0e05330a2c1f63b237', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
        ])
        replace('chrome/browser/search/background/BUILD.gn',
                '30e2e4a04ba388bf8c6887fa3db25d5b079f06a151dce93c35744431007a1bdc', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
        ])
        replace('chrome/browser/companion/text_finder/BUILD.gn',
                'afe1dfa86e42e108c940d8b0a4570deedd906a4d4f8bcaa9fa92f83e340faab4', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
        ])
        replace('chrome/browser/chooser_controller/BUILD.gn',
                'cde67472f95d136484cc1dd6887cc2a22b37ec4c0ddb2f9d9e458a87f38c605d', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
        ])
        replace('chrome/browser/ui/ai_overlay_dialog/BUILD.gn',
                'fb4cd3826349cd18ce2f961556a2dacc40a77ebff82b9f424af71d5516ef2196', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_desktop_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_desktop_android || is_gtos)'),
        ])
        replace('chrome/browser/ui/webui/ai_overlay_dialog/BUILD.gn',
                '27ad75b7860e243676a866076a19f9897455e4848daeffb296bd338840aefe06', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_desktop_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_desktop_android || is_gtos)'),
        ])
        replace('chrome/browser/ui/webui/accessibility/BUILD.gn',
                'f740c9828293a45d5813105f8bcea6f8b06de4ccd4881cb96844c5b7cd35d972', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
        ])
        for rel, expected in (
            ('chrome/browser/file_system_access/BUILD.gn',
             '179dc476b4948f7a06fe4375b12ea4cbac44f6055ed4dcd1d94fb33266862100'),
            ('chrome/browser/ui/file_system_access/BUILD.gn',
             '84af7e80461f46c90a1fccdf7c80aea6ecefc0d301d3c6444188c6b2f4d17f6f'),
            ('chrome/browser/ui/tabs/BUILD.gn',
             '2569f280913c9781b42dd7de12b4fe96fbafdc4be33dee6484fd02e5d284946a'),
            ('chrome/browser/search/BUILD.gn',
             'c1fbabfeb9ea92919572193602750763f29372fb01b42eb06e861c15890b15ea'),
            ('chrome/browser/ui/javascript_dialogs/BUILD.gn',
             '910f8c435bafbaa2f01a63f939714136d696bbc2acb0271a5aa50996c3545b3c'),
            ('chrome/browser/navigation_predictor/BUILD.gn',
             'a7e9ab78410153e99120ec10bf6e1f8b27f18c3b4ff90d9d9720d8c598d4c6e6'),
            ('chrome/browser/predictors/BUILD.gn',
             'a6430f429b65bbb615400bc8e72c5d1187d53082fe1d5fce03a93431b32a1a65'),
            ('chrome/browser/optimization_guide/BUILD.gn',
             'f096e48cdc3308545f2fc5f55d8f0dbb10be13224165a1f97d3b2f408d9ec21c'),
            ('chrome/browser/reduce_accept_language/BUILD.gn',
             'b6e5f02b27ab70fd83d6b6a896e92dad8747eac2c2e3d4a723d07cabcc98493a'),
            ('chrome/browser/ui/omnibox/BUILD.gn',
             '737c30e23b73fe1978ec9e494f64b110bd150daf8cbf55800fb9232f1e01cf5c'),
            ('chrome/browser/ui/find_bar/BUILD.gn',
             'b0e4532547af6e47ea0e743892b334c3a981b3ddb08f0c20a94533960592b7b5'),
            ('chrome/browser/ui/zoom/BUILD.gn',
             '7ac7f24ed5bcb4a8b386913a2dbe915398fb6140d10e82849d6a60a6b1c3e8d3'),
            ('chrome/browser/ui/blocked_content/BUILD.gn',
             'b839c01521fb7f3062c6183042177a3e43bba64ab7155a52999250443930400c'),
            ('chrome/browser/ui/tabs/alert/BUILD.gn',
             '75b57a38dba7c792c2aa88dda51e92f51e284444554da619c3abe03a2729d729'),
            ('chrome/browser/ui/page_info/BUILD.gn',
             'cfb02d172a20c11f8f240bac3539fa0a70fb38debd4aa4e7af38cf7da76baf01'),
            ('chrome/browser/ui/page_action/BUILD.gn',
             'dc757a20595bb8bc2384ed7b43caa231f26dc68fe2e1744d9d4a01eea05029b7'),
            ('chrome/browser/ui/login/BUILD.gn',
             '46f96348d4dad4c846fd7b6c553ea04b7a30bc08a48152a9c2feed3b9bff25e7'),
            ('chrome/browser/ui/exclusive_access/BUILD.gn',
             '20807ab7f8b98b1cae1c02d397221787eb7ed07ad2d790f28fc2a88763aa9a15'),
        ):
            replace(rel, expected, [
                (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
                 b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
            ])
        replace('chrome/browser/prefs/BUILD.gn',
                '8bda02ca8ade59b9f7dd943765cf271ccc85237bfe69baa0f9c3f0eba70ee526', [
            (b'import("//rlz/buildflags/buildflags.gni")',
             b'import("//rlz/buildflags/buildflags.gni")\n'
             b'import("//services/screen_ai/buildflags/features.gni")'),
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
            (b'      "//chrome/browser/screen_ai:prefs",\n', b''),
            (b'  } else {\n    deps += [\n      "//chrome/browser/actor/ui",',
             b'  } else {\n    if (enable_screen_ai_service) {\n'
             b'      deps += [ "//chrome/browser/screen_ai:prefs" ]\n    }\n'
             b'    deps += [\n      "//services/screen_ai/buildflags",\n'
             b'      "//chrome/browser/actor/ui",'),
        ])
        replace('chrome/browser/prefs/browser_prefs.cc',
                '0b71c1378ae789243f3877de1253eabf683fa73647227fed0179cc1b1dd21203', [
            (b'#include "build/build_config.h"\n',
             b'#include "build/build_config.h"\n#include "services/screen_ai/buildflags/buildflags.h"\n'),
            (b'#include "chrome/browser/screen_ai/pref_names.h"\n',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'#include "chrome/browser/screen_ai/pref_names.h"\n#endif\n'),
            (b'#if !BUILDFLAG(IS_ANDROID)\n  screen_ai::RegisterLocalStatePrefs(registry);\n'
             b'#endif  // !BUILDFLAG(IS_ANDROID)',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n  screen_ai::RegisterLocalStatePrefs(registry);\n#endif'),
        ])
        replace('chrome/browser/component_updater/BUILD.gn',
                '782521ab45b2e0a352311d0bddb04b09c8930c476a4fe2167856f57f87cc47e2', [
            (b'import("//net/features.gni")',
             b'import("//net/features.gni")\nimport("//services/screen_ai/buildflags/features.gni")'),
            (b'  if (!is_android && !is_chromeos) {\n    public += [ "screen_ai_component_installer.h" ]',
             b'  if (enable_screen_ai_service && !is_chromeos) {\n'
             b'    public += [ "screen_ai_component_installer.h" ]'),
            (b'  if (!is_android && !is_chromeos) {\n    sources += [ "screen_ai_component_installer.cc" ]',
             b'  deps += [ "//services/screen_ai/buildflags" ]\n'
             b'  if (enable_screen_ai_service && !is_chromeos) {\n'
             b'    sources += [ "screen_ai_component_installer.cc" ]'),
        ])
        replace('chrome/browser/component_updater/registration.cc',
                '09ca87c810fe7d441f48cc1918ac036d01a57dc2ffb5fe61f8d33d32cc88fcdb', [
            (b'#include "build/build_config.h"\n',
             b'#include "build/build_config.h"\n#include "services/screen_ai/buildflags/buildflags.h"\n'),
            (b'#else\n#include "chrome/browser/component_updater/screen_ai_component_installer.h"\n'
             b'#endif  // BUILDFLAG(IS_ANDROID)',
             b'#elif BUILDFLAG(ENABLE_SCREEN_AI_SERVICE) && !BUILDFLAG(IS_CHROMEOS)\n'
             b'#include "chrome/browser/component_updater/screen_ai_component_installer.h"\n#endif'),
            (b'#if !BUILDFLAG(IS_ANDROID) && !BUILDFLAG(IS_CHROMEOS)\n'
             b'  ManageScreenAIComponentRegistration(cus, g_browser_process->local_state());\n'
             b'#endif  // !BUILDFLAG(IS_ANDROID) && !BUILDFLAG(IS_CHROMEOS)',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE) && !BUILDFLAG(IS_CHROMEOS)\n'
             b'  ManageScreenAIComponentRegistration(cus, g_browser_process->local_state());\n#endif'),
        ])
        replace('chrome/browser/renderer_context_menu/BUILD.gn',
                'a3b3a9ccfcac5ad98a9ebdd6292a4179e2167ae6caa526adad5d10ac2ab4b8ae', [
            (b'import("//components/spellcheck/spellcheck_build_features.gni")',
             b'import("//components/compose/features.gni")\n'
             b'import("//components/spellcheck/spellcheck_build_features.gni")'),
            (b'      "//chrome/browser/autocomplete",\n      "//chrome/browser/compose",\n',
             b'      "//chrome/browser/autocomplete",\n'),
            (b'  if (enable_extensions) {\n    sources += [\n      "context_menu_content_type_app_mode.cc",',
             b'  if (enable_compose && !is_android) {\n'
             b'    deps += [ "//chrome/browser/compose" ]\n  }\n\n'
             b'  if (enable_extensions) {\n    sources += [\n      "context_menu_content_type_app_mode.cc",'),
            (b'    deps += [\n      "//chrome/browser/compose",\n      "//chrome/browser/indigo",\n    ]',
             b'    deps += [ "//chrome/browser/indigo" ]\n'
             b'    if (enable_compose) {\n      deps += [ "//chrome/browser/compose" ]\n    }'),
            (b'      "//chrome/browser/compose:test_support",\n', b''),
            (b'    if (is_linux || is_chromeos || is_win) {\n      sources += [',
             b'    if (enable_compose) {\n      deps += [ "//chrome/browser/compose:test_support" ]\n    }\n\n'
             b'    if (is_linux || is_chromeos || is_win) {\n      sources += ['),
        ])
        replace('chrome/browser/net/BUILD.gn',
                '60a1b60d198ab2bf8c8ac443d5244f32d075495cea5f36c64ebf1476942e0d3a', [
            (b'import("//components/offline_pages/buildflags/features.gni")',
             b'import("//components/enterprise/buildflags/buildflags.gni")\n'
             b'import("//components/offline_pages/buildflags/features.gni")'),
            (b'    "//components/enterprise/encryption/cache",\n', b''),
            (b'  if (enable_offline_pages) {\n    deps += [ "//chrome/browser/offline_pages" ]',
             b'  if (enterprise_cache_encryption) {\n'
             b'    deps += [ "//components/enterprise/encryption/cache" ]\n  }\n\n'
             b'  if (enable_offline_pages) {\n    deps += [ "//chrome/browser/offline_pages" ]'),
        ])
        replace('chrome/browser/net/profile_network_context_service.h',
                '108659b286cb60cc3a15db8b5413f248d3b1b2b32fb1c39f8cecf8c9751bf2b3', [
            (b'#include "chrome/browser/enterprise/encryption/cache_encryption_provider_impl.h"\n', b''),
            (b'#include "net/net_buildflags.h"\n',
             b'#include "net/net_buildflags.h"\n\n#if BUILDFLAG(ENTERPRISE_CACHE_ENCRYPTION)\n'
             b'#include "chrome/browser/enterprise/encryption/cache_encryption_provider_impl.h"\n#endif\n'),
        ])
        replace('chrome/browser/net/system_network_context_manager.cc',
                'de494c5b56b845a3262396beb8c8ee6d65c1b626d0118677352f94465a54ad5b', [
            (b'#include "chrome/browser/enterprise/encryption/cache_encryption_provider_impl.h"\n', b''),
            (b'#include "components/enterprise/encryption/cache/utils.h"\n', b''),
        ])
        replace('chrome/browser/ui/webui/settings/BUILD.gn',
                '47d51926d9ee781fbfc2c7f2efc8149e594e4a0fdd265be239e18bca075a0c0b', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_gtos)'),
            (b'import("//components/signin/features.gni")',
             b'import("//components/compose/features.gni")\n'
             b'import("//components/signin/features.gni")\n'
             b'import("//services/screen_ai/buildflags/features.gni")'),
            (b'    "//chrome/browser/screen_ai:screen_ai_install_state",\n    "//chrome/browser/themes",',
             b'    "//services/screen_ai/buildflags",\n    "//chrome/browser/themes",'),
            (b'    "//chrome/browser/compose",\n    "//chrome/browser/content_settings",',
             b'    "//components/compose:buildflags",\n'
             b'    "//components/compose/core/browser:features",\n'
             b'    "//chrome/browser/content_settings",'),
            (b'  if (is_chrome_branded) {\n    sources += [ "on_device_ai_settings_handler.cc" ]',
             b'  if (enable_compose) {\n    deps += [ "//chrome/browser/compose" ]\n  }\n\n'
             b'  if (is_chrome_branded) {\n    sources += [ "on_device_ai_settings_handler.cc" ]'),
            (b'  allow_circular_includes_from = [ "//chrome/browser/ui/safety_hub" ]',
             b'  if (enable_screen_ai_service) {\n'
             b'    public_deps += [ "//chrome/browser/screen_ai:screen_ai_install_state" ]\n  }\n\n'
             b'  allow_circular_includes_from = [ "//chrome/browser/ui/safety_hub" ]'),
            (b'        "accessibility_main_handler_unittest.cc",\n        "settings_manage_profile_handler_unittest.cc",',
             b'        "settings_manage_profile_handler_unittest.cc",'),
            (b'        "//chrome/browser/profiles",\n        "//chrome/browser/screen_ai:screen_ai_install_state",\n'
             b'        "//ui/accessibility",\n      ]\n    }',
             b'        "//chrome/browser/profiles",\n        "//ui/accessibility",\n      ]\n'
             b'      if (enable_screen_ai_service) {\n'
             b'        sources += [ "accessibility_main_handler_unittest.cc" ]\n'
             b'        deps += [ "//chrome/browser/screen_ai:screen_ai_install_state" ]\n      }\n    }'),
        ])
        replace('chrome/browser/ui/webui/settings/settings_ui.cc',
                'f868d2945f5c00a49d4fc80d33a2c9f32b9eb216ec04d9de0712d38dce046430', [
            (b'#include "chrome/browser/compose/compose_enabling.h"\n', b''),
            (b'#include "components/compose/core/browser/compose_features.h"\n',
             b'#include "components/compose/buildflags.h"\n'
             b'#include "components/compose/core/browser/compose_features.h"\n\n'
             b'#if BUILDFLAG(ENABLE_COMPOSE)\n'
             b'#include "chrome/browser/compose/compose_enabling.h"\n#endif\n'),
        ])
        replace('chrome/browser/ui/webui/settings/accessibility_main_handler.h',
                '648243c22f1dca206875de40ae171e3ebf07e8e09219d0c752c25865ad6f3f8d', [
            (b'#include "base/scoped_observation.h"\n#include "build/build_config.h"\n'
             b'#include "chrome/browser/screen_ai/screen_ai_install_state.h"\n'
             b'#include "chrome/browser/ui/webui/settings/settings_page_ui_handler.h"\n',
             b'#include "build/build_config.h"\n'
             b'#include "chrome/browser/ui/webui/settings/settings_page_ui_handler.h"\n'
             b'#include "services/screen_ai/buildflags/buildflags.h"\n\n'
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n#include "base/scoped_observation.h"\n'
             b'#include "chrome/browser/screen_ai/screen_ai_install_state.h"\n#endif\n'),
            (b'    : public ::settings::SettingsPageUIHandler,\n'
             b'      public screen_ai::ScreenAIInstallState::Observer {',
             b'    : public ::settings::SettingsPageUIHandler\n'
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'      , public screen_ai::ScreenAIInstallState::Observer\n#endif\n{'),
            (b'  // screen_ai::ScreenAIInstallState::Observer:',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n  // screen_ai::ScreenAIInstallState::Observer:'),
            (b'  void OnScreenAIInstallStateDestroying() override;\n',
             b'  void OnScreenAIInstallStateDestroying() override;\n#endif\n'),
            (b'  void HandleGetScreenAIInstallState(const base::ListValue& args);\n',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'  void HandleGetScreenAIInstallState(const base::ListValue& args);\n#endif\n'),
            (b'  base::ScopedObservation<screen_ai::ScreenAIInstallState,',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'  base::ScopedObservation<screen_ai::ScreenAIInstallState,'),
            (b'      component_ready_observer_{this};\n',
             b'      component_ready_observer_{this};\n#endif\n'),
        ])
        replace('chrome/browser/ui/webui/settings/accessibility_main_handler.cc',
                'de11e580f91232394f3d921478203ba3833a8367d1faa7ab96533736f345c262', [
            (b'  web_ui()->RegisterMessageCallback(\n      "getScreenAiInstallState",',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'  web_ui()->RegisterMessageCallback(\n      "getScreenAiInstallState",'),
            (b'          &AccessibilityMainHandler::HandleGetScreenAIInstallState,\n'
             b'          base::Unretained(this)));\n}',
             b'          &AccessibilityMainHandler::HandleGetScreenAIInstallState,\n'
             b'          base::Unretained(this)));\n#endif\n}'),
            (b'  if (features::IsMainNodeAnnotationsEnabled()) {\n    CHECK(!component_ready_observer_.IsObserving());',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'  if (features::IsMainNodeAnnotationsEnabled()) {\n    CHECK(!component_ready_observer_.IsObserving());'),
            (b'        screen_ai::ScreenAIInstallState::GetInstance());\n  }\n}',
             b'        screen_ai::ScreenAIInstallState::GetInstance());\n  }\n#endif\n}'),
            (b'  if (features::IsMainNodeAnnotationsEnabled()) {\n    component_ready_observer_.Reset();\n  }\n}',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'  if (features::IsMainNodeAnnotationsEnabled()) {\n    component_ready_observer_.Reset();\n  }\n#endif\n}'),
            (b'void AccessibilityMainHandler::DownloadProgressChanged(double progress) {',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'void AccessibilityMainHandler::DownloadProgressChanged(double progress) {'),
            (b'void AccessibilityMainHandler::HandleGetScreenReaderState(',
             b'#endif  // BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n\n'
             b'void AccessibilityMainHandler::HandleGetScreenReaderState('),
        ])
        replace('chrome/browser/ui/webui/settings/shared_settings_localized_strings_provider.cc',
                'eb77c74507caf0a15202be1271a8a0657fb1141f9196b71d96c6500205b2a181', [
            (b'#include "build/build_config.h"\n',
             b'#include "build/build_config.h"\n#include "services/screen_ai/buildflags/buildflags.h"\n'),
            (b'      "mainNodeAnnotationsEnabled",\n'
             b'      base::FeatureList::IsEnabled(features::kMainNodeAnnotations));',
             b'      "mainNodeAnnotationsEnabled",\n'
             b'      BUILDFLAG(ENABLE_SCREEN_AI_SERVICE) &&\n'
             b'          base::FeatureList::IsEnabled(features::kMainNodeAnnotations));'),
        ])
        replace('chrome/browser/importer/BUILD.gn',
                '562e975ab7b4a4e5e3be159dbfb6c1fb93938d9ae2b9ef16548a8821e894b0f4', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_gtos)'),
        ])
        replace('chrome/browser/importer/importer_list.cc',
                '3bbc0f8a3c747fc24a85a4582fe5646e1f419717c51b887f06c9551be71f1abe', [
            (b'void DetectFirefoxProfiles(', b'#if !BUILDFLAG(IS_GTOS)\nvoid DetectFirefoxProfiles('),
            (b'std::vector<user_data_importer::SourceProfile> DetectSourceProfilesWorker(',
             b'#endif  // !BUILDFLAG(IS_GTOS)\n\nstd::vector<user_data_importer::SourceProfile> DetectSourceProfilesWorker('),
            (b'#else\n  DetectFirefoxProfiles(locale, &profiles);\n#endif',
             b'#elif !BUILDFLAG(IS_GTOS)\n  DetectFirefoxProfiles(locale, &profiles);\n#endif'),
        ])
        for rel, expected in (
            ('chrome/browser/importer/firefox_profile_lock.h',
             '16ff5f1b7fb06a5a323b194325c58ac9070f5a26c972c480fa0b0244b8ce1bdc'),
            ('chrome/browser/importer/firefox_profile_lock.cc',
             '82c2119a3a1e585421457add8eacd2faaa981cff67ca5d19b5f74dedc5f80fc8'),
        ):
            replace(rel, expected, [(b'#elif BUILDFLAG(IS_POSIX)',
                                     b'#elif BUILDFLAG(IS_POSIX) || BUILDFLAG(IS_GTOS)')])
        replace('chrome/browser/importer/firefox_profile_lock_posix.cc',
                'ad54b231e927950954387c85a1bfea72231f2fe4915c8d096c5e95842c407621', [
            (b'#include "base/files/file_util.h"\n',
             b'#include "base/files/file_util.h"\n#include "build/build_config.h"\n'),
            (b'  bool fcntl_lock = LockWithFcntl();',
             b'#if BUILDFLAG(IS_GTOS)\n  // Direct access to a live Firefox profile is unsupported.\n  return;\n#else\n  bool fcntl_lock = LockWithFcntl();'),
            (b'    lock_fd_ = open(old_lock_file_.value().c_str(), O_CREAT | O_EXCL, 0644);\n  }\n}',
             b'    lock_fd_ = open(old_lock_file_.value().c_str(), O_CREAT | O_EXCL, 0644);\n  }\n#endif\n}'),
            (b'bool FirefoxProfileLock::LockWithFcntl() {',
             b'#if !BUILDFLAG(IS_GTOS)\nbool FirefoxProfileLock::LockWithFcntl() {'),
            (b'    // We have the lock.\n    return true;\n  }\n}\n',
             b'    // We have the lock.\n    return true;\n  }\n}\n#endif  // !BUILDFLAG(IS_GTOS)\n'),
        ])
        replace('chrome/browser/media/webrtc/BUILD.gn',
                '2143fd15edcc9e65ab53b9e6adea8fa2319bfbd126306f3c9689ecda815105eb', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
            (b'if (is_linux && use_ozone) {', b'if ((is_linux || is_gtos) && use_ozone) {'),
        ])
        replace('chrome/browser/media/webrtc/webrtc_log_uploader.cc',
                'a62e41859db0f3dc79d47bc17896e33bb5cd074f2512a2e5bb2474f0a2a1711f', [
            (b'#else\n#error Platform not supported.',
             b'#elif BUILDFLAG(IS_GTOS)\n  const char product[] = "Chrome_GTOS";\n#else\n#error Platform not supported.'),
        ])
        replace('chrome/browser/picture_in_picture/BUILD.gn',
                'c54912c3c8a3eb02a80a78df4811282df1d299411ae7ce868a83ba154699e16e', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
            (b'use_widget_occlusion_helper = is_linux\n',
             b'use_widget_occlusion_helper = is_linux || is_gtos\n'),
        ])
        replace('chrome/browser/download/bubble/BUILD.gn',
                '2e212357b4c7581eaba57e49e7b624561ca0e7009126518e62652b2787c3da2f', [
            (b'assert(is_win || is_mac || is_linux)',
             b'assert(is_win || is_mac || is_linux || is_gtos)'),
        ])
        replace('chrome/browser/ui/tab_contents/BUILD.gn',
                '328167e1007e92bc1e162e862cea34e02374bd3962a1f45e795ef22583deccec', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
            (b'if (is_win || is_mac || is_linux || is_chromeos) {\n    sources += [\n      "chrome_web_contents_menu_helper.h",',
             b'if (is_win || is_mac || is_linux || is_chromeos || is_gtos) {\n    sources += [\n      "chrome_web_contents_menu_helper.h",'),
            (b'if (is_win || is_mac || is_linux || is_chromeos) {\n    sources += [\n      "chrome_web_contents_menu_helper.cc",',
             b'if (is_win || is_mac || is_linux || is_chromeos || is_gtos) {\n    sources += [\n      "chrome_web_contents_menu_helper.cc",'),
        ])
        replace('chrome/browser/ui/BUILD.gn',
                '41ed3018c94636449151d0aa4935e8deb670a7321056906212ceeb925e26238b', [
            (b'      "//chrome/browser/safe_browsing",\n'
             b'      "//chrome/browser/screen_ai:screen_ai_service_router_factory",\n'
             b'      "//chrome/browser/smart_card",',
             b'      "//chrome/browser/safe_browsing",\n      "//chrome/browser/smart_card",'),
            (b'    if (is_win || is_chromeos) {\n      deps += [\n'
             b'        "//chrome/browser/ui/webui/signin:inline_login",',
             b'    if (enable_screen_ai_service) {\n'
             b'      deps += [ "//chrome/browser/screen_ai:screen_ai_service_router_factory" ]\n    }\n\n'
             b'    if (is_win || is_chromeos) {\n      deps += [\n'
             b'        "//chrome/browser/ui/webui/signin:inline_login",'),
            (b'  if (is_win || is_mac || is_linux || is_chromeos) {\n    deps += [\n      "//chrome/browser/lifetime:termination_notification",',
             b'  if (is_win || is_mac || is_linux || is_chromeos || is_gtos) {\n    deps += [\n      "//chrome/browser/lifetime:termination_notification",'),
        ])
        for rel, expected in (
            ('chrome/browser/ui/frame/BUILD.gn',
             'ba3ae16440cea8827d3b767c6c62a7b151c261587660b3395c623dffd0054a07'),
            ('chrome/browser/ui/views/hats/BUILD.gn',
             'c0590dc025bb453b10f855cc1c923e661d47849b05bb5c4947f0ca38ad17b9ff'),
            ('chrome/browser/ui/global_media_controls/BUILD.gn',
             'e1780abb57780f779c9b582fc5ee840ab190ed4ffd4ffeccf710744bb5cde8c0'),
            ('chrome/browser/sharing_hub/BUILD.gn',
             '98afde2d97716c35b730100f9cf49711428d1a2860e09a18f858ed67cd1d470c'),
            ('chrome/browser/ui/bookmarks/BUILD.gn',
             '58362a5213cc497dea3995014d5c5db54d29b0eaaf965c6de07a8d003b02d1a6'),
            ('chrome/browser/ui/global_error/BUILD.gn',
             'cd3381ebeb01279540db1c7a8b5d8c92e46ff2d788daca6ff28cdd9bb60fb9ce'),
            ('chrome/browser/ui/toasts/BUILD.gn',
             'b341164846b066e9b3c2dc054c53aad98f9a86cdcc4ac7934af35c076dad3e17'),
            ('chrome/browser/ui/views/app_menu/BUILD.gn',
             '2fa97a3e7f91256d6a88e6d8cc3bca00f760c52de6ce26c53651718e3fc46fcf'),
            ('chrome/browser/ui/views/bubble/BUILD.gn',
             'f578cb031ff80c68a4045f95037aff7e0f37ad8cf23316a3138f1e31fae576bd'),
            ('chrome/browser/ui/permission_bubble/BUILD.gn',
             'a79ec7fd32c6bd341544a9e552d1e3d405af1215c434db54d23ea277d4e9915a'),
            ('chrome/browser/ui/user_education/BUILD.gn',
             '259cd306149ab5b816ee2900e52de0318fdd7ec434528eade4da09316fb5697c'),
            ('chrome/browser/ui/sharing_hub/BUILD.gn',
             '730148e6f9581a6368cf96f8999bb4c2ebe1b1c1c775efd445654f419345fab4'),
            ('chrome/browser/ui/views/side_panel/BUILD.gn',
             '3c088a1b78a2ca5415445db77868573b9610afada34cfcb48c3142a75110a0f5'),
            ('chrome/browser/ui/content_settings/BUILD.gn',
             'fb502865ca088c93df3c229ae95a7b79bbe3180b6e578b8e49d536dfcdcd80dc'),
            ('chrome/browser/ui/views/animations/BUILD.gn',
             'ecacd2a032b956898ec8f220205159c920bc0597317f63e3aa9c7794c59eeadc'),
        ):
            replace(rel, expected, [
                (b'assert(is_win || is_mac || is_linux || is_chromeos)',
                 b'assert(is_win || is_mac || is_linux || is_chromeos || is_gtos)'),
            ])
        replace('chrome/browser/ui/pdf/BUILD.gn',
                '6df8c3db69ca48fa2b153ed63938963e0fecaa964a32e71b052b853a7e4ee56d', [
            (b'assert(enable_screen_ai_service)\n', b''),
            (b'    "//chrome/browser/screen_ai:screen_ai_install_state",\n', b''),
            (b'    "//pdf:features",\n  ]\n}',
             b'    "//pdf:features",\n    "//services/screen_ai/buildflags",\n  ]\n'
             b'  if (enable_screen_ai_service) {\n'
             b'    deps += [ "//chrome/browser/screen_ai:screen_ai_install_state" ]\n  }\n}'),
        ])
        replace('chrome/browser/ui/pdf/chrome_pdf_document_helper_client.cc',
                '7dbabad1d4180e6738ddf9ae5432f125c7352de9dfff7652cc4507e21a1d34b7', [
            (b'#include "chrome/browser/screen_ai/screen_ai_install_state.h"\n', b''),
            (b'namespace {\n', b'#include "services/screen_ai/buildflags/buildflags.h"\n\n'
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'#include "chrome/browser/screen_ai/screen_ai_install_state.h"\n'
             b'#endif\n\nnamespace {\n'),
            (b'void MaybeHideSearchifyFeaturePromo(',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\nvoid MaybeHideSearchifyFeaturePromo('),
            (b'void LogGlicSummarizeMetrics(', b'#endif\n\nvoid LogGlicSummarizeMetrics('),
            (b'  // Show the promo only when ScreenAI component is available',
             b'#if BUILDFLAG(ENABLE_SCREEN_AI_SERVICE)\n'
             b'  // Show the promo only when ScreenAI component is available'),
            (b'      base::BindRepeating(&MaybeHideSearchifyFeaturePromo)));\n}',
             b'      base::BindRepeating(&MaybeHideSearchifyFeaturePromo)));\n#endif\n}'),
        ])
        replace('chrome/browser/ui/safety_hub/BUILD.gn',
                'adfbfbacd1ecdd128c494d3e1b8d89125225fe7b49e8f525f7b0a929d500f5a8', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
        ])
        replace('chrome/browser/ai/BUILD.gn',
                '145ffd4571546c1afa0396e12b630034dbf7a644ebe86f8579b947e220cb53cf', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
        ])
        replace('chrome/browser/commerce/BUILD.gn',
                '3dd7d5cbc4f65768dd7bd4d164f194ffc89e59756906b4e89863357eab939b08', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
        ])
        for rel, expected in (
            ('chrome/browser/ui/media_router/BUILD.gn',
             'dc369213f484257ceb2f0772e04b0812608e9af689918c139fcaf7fc9b1cf492'),
            ('chrome/browser/ui/toolbar/cast/BUILD.gn',
             '033c3d6828b9d89fcc879dae65ac047f25fa12530bac8e961b759c7ad6e728f8'),
            ('chrome/browser/ui/autofill/email_verifier/BUILD.gn',
             '3590fd77a6aeab4ace068dee53284b3b729a292726cb1b52e8ed7e84261fa9fb'),
            ('chrome/browser/ui/views/toolbar/BUILD.gn',
             'fc5101e1cc3a019a0983bdc793ce509cc867a689a778b754145c3897b4adad4c'),
            ('chrome/browser/ui/views/download/BUILD.gn',
             '41156f9f54b1af784bfb82b6e39bc75ff18f6305674a0f710dca3f4e0c8a0b45'),
        ):
            replace(rel, expected, [
                (b'assert(is_win || is_mac || is_linux || is_chromeos)',
                 b'assert(is_win || is_mac || is_linux || is_chromeos || is_gtos)'),
            ])
        for rel, expected in (
            ('chrome/browser/ui/autofill/BUILD.gn',
             'b4524134fcb07a7135eeaa712fe9a8f1f1ddff0e0f9a1452c80ddddec02b5cb9'),
            ('chrome/browser/ui/autofill/autofill_ai/BUILD.gn',
             '8610f0fda705b4bcb7616e3d25d8fe218d4d89c4e581aa2d0bda4667975869f5'),
            ('chrome/browser/ui/autofill/payments/BUILD.gn',
             '33b9625902a8b2ac6489d9c2600ba32c4b0876db50e7e90090b3acef6d9fa30e'),
        ):
            replace(rel, expected, [
                (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
                 b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
            ])
        for directory, expected, other_platforms in (
            ('content_settings', 'e56db28044675be76b8d9b3f5bab0aff64832689ffeb0c9995c16001340699d1', b' || is_chromeos || is_android'),
            ('lookalikes', '4686d9843bb92a4762f840c7319069ad4ab1f3985f1cbc9bd9890a8e62a3f8c2', b' || is_chromeos || is_android'),
            ('predictors/lcp_critical_path_predictor', '11247e64680c384609a95d21896b0e4afd0ea8d35d2da70a877790fd875a50f8', b' || is_chromeos || is_android'),
            ('preloading/prefetch/no_state_prefetch', '5d95d4ca3fb5975e43e51f443b5de5faea5bc5daeb16a088c2283614a008dd63', b' || is_chromeos || is_android'),
            ('ui/download', '221badf51f770a03698e17ba5c319b33e83eb10731c00dd14f35d8ab76626cb9', b''),
            ('ui/read_anything', 'dc8d53780ffbb625e3cc219dce05f8c7330817e7ea2570db886318a2a8392d5a', b' || is_chromeos'),
            ('ui/tabs/saved_tab_groups', 'ae5a23029f01e1118ab1f4b5fe5eeee60c20f638108a6cb980aa922219806553', b' || is_chromeos'),
            ('ui/views/location_bar/cookie_controls', 'd74130793e30ad11f977048cfa0f14ff6921bb3c6914898d0b0808378bf687ad', b' || is_chromeos'),
            ('ui/webui/app_settings', 'b7f922ab5afb7685ebb38ac61888b77172ced9bbc170e7231667182f8e7f8175', b''),
            ('ui/webui/util', '9454940da23b43422ad0f477993ec4685d9e0aa42cc3bc2a72c21922da504ec0', b' || is_chromeos'),
            ('ui/hats', '53d7b63f6e84de1a211efb5600ab79be8ef4bbd295baf9f1f91273ba094ddc38', b' || is_chromeos || is_android'),
            ('search_engines', '74f9e9ac76bfb834c5a63a98858167ce9e0bb5e313aed30fdc11aa60f58fec52', b' || is_chromeos || is_android'),
            ('search_engine_choice', 'd9075321d50e54d2b9d83da3b58e13b6b4a394ad4c48fd90bdb20b00906ae991', b' || is_chromeos || is_android'),
            ('sync', '52d4e34c02961b3534d70ee4bbfd778afe7cabb48b8228800008625247255963', b' || is_chromeos || is_android'),
            ('ui/apps', 'b545709809a3ef24d85e7c87cf556c2dd8138326278a10b8d827633aaf20f514', b' || is_chromeos'),
            ('ui/bluetooth', '558de463517daaa751c2a371540f821da211f265b1e2d5c8ae43254adbdcd9a9', b' || is_chromeos || is_android'),
            ('ui/webui/about', 'ea84e9a27e52626b4ae50ecf4062bd31cdd051b41b9af5484e211d6c5d0d8563', b' || is_chromeos || is_android'),
            ('feedback', '0f64f6bdd09b464c7577f8c3c1ada636c142db3f5b2ffe822fd7e84f41384eb8', b' || is_chromeos || is_android'),
            ('hid', '84d8d3e96cb07b43c0401cb37b7c2da984f25c04a40bacae90ec64fdc141f67e', b' || is_chromeos || is_android'),
            ('memory', 'e1ed39d278d9c7d7e0b829367b3c3a9f1150e51e31377a1ece7fa81c028f3bf9', b' || is_chromeos || is_android'),
        ):
            gate = b'assert(is_win || is_mac || is_linux' + other_platforms
            replace(f'chrome/browser/{directory}/BUILD.gn', expected,
                    [(gate + b')', gate + b' || is_gtos)')])
        # The existing desktop client reads Chromium's persisted country and
        # does not call a Linux system service.
        replace('chrome/browser/regional_capabilities/BUILD.gn',
                '54c4164f4d22555f4916d31c36ab5ba2682bc957f378b38aaf4402338a53e8e1', [
            (b'assert(is_win || is_mac || is_linux || is_chromeos || is_android)',
             b'assert(is_win || is_mac || is_linux || is_chromeos || is_android || is_gtos)'),
            (b'  if (is_linux) {\n    sources += [\n      "regional_capabilities_service_client_linux.cc",',
             b'  if (is_linux || is_gtos) {\n    sources += [\n      "regional_capabilities_service_client_linux.cc",'),
        ])
        replace('chrome/browser/regional_capabilities/regional_capabilities_service_factory.cc',
                '6af2758f2361c0586e884b72fa34fe2811e220a51291c9a731e915c92f0c89f5', [
            (b'#if BUILDFLAG(IS_LINUX)\n', b'#if BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_GTOS)\n'),
            (b'#elif BUILDFLAG(IS_LINUX)\n', b'#elif BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_GTOS)\n'),
        ])
        replace('components/webapps/isolated_web_apps/BUILD.gn',
                '6221d8e7fbaf4a696246f134d5fe39c945523598b3b2ebb430b02bc9082275d6', [
            (b'assert(is_chromeos || is_win || is_mac || is_linux,',
             b'assert(is_chromeos || is_win || is_mac || is_linux || is_gtos,'),
        ])
        rel = 'chrome/browser/shell_integration_gtos.cc'
        shell_backend = port.private_target(view.resolve(), rel)
        data = (platform / port.ADDITIONS[rel]).read_bytes()
        assert hashlib.sha256(data).hexdigest() == port.ADDITION_SHA256[rel], rel
        with shell_backend.open('xb') as stream:
            stream.write(data)
        print('BROWSER_SDK_INPUT chrome/browser/shell_integration_gtos.cc',
              hashlib.sha256(data).hexdigest(), flush=True)
        if browser_sdk:
            for rel in ('mojo/core/BUILD.gn', 'mojo/core/channel.cc',
                        'mojo/core/ipcz_driver/transport.cc', 'mojo/core/platform_handle_utils.cc',
                        'mojo/public/c/system/platform_handle.h',
                        'mojo/public/cpp/platform/platform_handle.h',
                        'mojo/public/cpp/platform/platform_handle.cc',
                        'mojo/public/cpp/platform/platform_channel.cc',
                        'mojo/public/cpp/platform/platform_channel.h',
                        'content/common/BUILD.gn',
                        'content/common/pseudonymization_salt.cc',
                        'content/common/pseudonymization_salt.h',
                        'content/browser/child_process_launcher_helper.cc',
                        'content/browser/child_process_launcher_helper.h',
                        'content/child/child_thread_impl.cc'):
                target = port.private_target(view.resolve(), rel)
                assert target.is_symlink(), rel
                original = (full / rel).read_bytes()
                assert hashlib.sha256(original).hexdigest() == port.INPUTS[rel], rel
                target.unlink()
                with target.open('xb') as stream:
                    stream.write(original)
                patch = platform / 'patches' / port.candidate.patch_name(rel)
                subprocess.run(['/usr/bin/patch', '--batch', '--fuzz=0', '--forward',
                                '--no-backup-if-mismatch', str(target), str(patch)], cwd=view, check=True)
                print('BROWSER_SDK_INPUT', rel, hashlib.sha256(target.read_bytes()).hexdigest(), flush=True)
            for rel in ('mojo/core/channel_gtos.cc', 'base/process/process_gtos.cc',
                        'base/process/process_metrics_gtos.cc',
                        'content/browser/child_process_launcher_helper_gtos.cc'):
                target = port.private_target(view.resolve(), rel)
                source = port.addition_source(view, rel, port.ADDITIONS[rel])
                data = source.read_bytes()
                if target.is_symlink():
                    target.unlink()
                with target.open('xb') as stream:
                    stream.write(data)
                target.chmod(0o444)
                assert target.read_bytes() == source.read_bytes(), rel
                print('BROWSER_SDK_INPUT', rel, hashlib.sha256(data).hexdigest(), flush=True)
            for name, source in (
                ('browser_entry.cc', platform / 'content/entry_gtos.cc'),
                ('browser_heap.cc', prior / 'content/shell/app/heap_gtos.cc'),
                ('native-start.s', prior / 'content/shell/app/native-start.s'),
                ('native.ld', prior / 'content/shell/app/native.ld'),
            ):
                rel = 'build/config/gtos/runtime/' + name
                target = port.private_target(view.resolve(), rel)
                data = source.read_bytes()
                with target.open('xb') as stream:
                    stream.write(data)
                print('BROWSER_SDK_INPUT', rel, hashlib.sha256(data).hexdigest(), flush=True)
            for name in ('content_launch_abi.h', 'loopback_abi.h', 'scheduling_abi.h'):
                rel = 'build/config/gtos/include/process/' + name
                source = port.addition_source(view, rel, port.ADDITIONS[rel])
                target = port.private_target(view.resolve(), rel)
                data = source.read_bytes()
                if target.is_symlink():
                    target.unlink()
                with target.open('xb') as stream:
                    stream.write(data)
                target.chmod(0o444)
                assert not target.is_symlink() and target.read_bytes() == source.read_bytes(), rel
                print('BROWSER_SDK_INPUT', rel, hashlib.sha256(data).hexdigest(), flush=True)
    if render_regions:
        for rel in ('ui/ozone/platform/gtos/surface_factory_gtos.cc',
                    'build/config/gtos/include/process/native_window_frame.h',
                    'build/config/gtos/include/process/window_abi.h'):
            target = port.private_target(view.resolve(), rel)
            assert target.is_symlink(), rel
            data = (platform / port.ADDITIONS[rel]).read_bytes()
            target.unlink()
            with target.open('xb') as stream:
                stream.write(data)
            print('RENDER_SOURCE', rel, hashlib.sha256(data).hexdigest(), flush=True)
for name in ('chrome/BUILD.gn', 'build/config/BUILDCONFIG.gn', '.gn'):
    path = view / name
    assert path.is_file(), name
    print('BROWSER_SOURCE', name, path.resolve(), hashlib.sha256(path.read_bytes()).hexdigest(), flush=True)
print('BROWSER_VIEW', reused, 'SDK view entries', supplied, 'upstream entries', flush=True)
