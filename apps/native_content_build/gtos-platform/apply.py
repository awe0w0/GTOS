#!/usr/bin/env python3
"""Apply GTOS platform changes only to a previously composed private view."""
import argparse
import importlib.util
import json
import os
import shutil
import subprocess
from pathlib import Path

HERE = Path(__file__).resolve().parent
TYPESCRIPT_LIBRARY = 'third_party/typescript/linux-amd64/src/lib'
spec = importlib.util.spec_from_file_location('candidate', HERE.parent / 'port-candidate-r20/candidate.py')
candidate = importlib.util.module_from_spec(spec)
spec.loader.exec_module(candidate)

BROWSER_SDK_INPUTS = {
    'chrome/BUILD.gn':
        '8002f62f3203cf068c16c242441e61aa1b1ca8b81af2a7132c5d0acbe3c84aa8',
    'chrome/app/chrome_main.cc':
        '9bca15fa0892300b0696f4fab3d4d6559bd62abaab746be00512a674fc2a1d43',
    'third_party/webrtc/rtc_base/cpu_info.cc':
        'afc5e9398507fba980a92f2c102cf436201f887f01d3ec64ed88ee269bf558e9',
}

BROWSER_CRASHPAD_INPUTS = {
    'chrome/browser/enterprise/connectors/reporting/BUILD.gn':
        '73af2924d02ef4d63aaeb32c7533673acda438e242a276bfedb8dd8a7ba30a06',
    'chrome/browser/enterprise/connectors/reporting/browser_crash_event_router.cc':
        'ecdc93645312af914bd8e98a40e7975ab60119cada13b3fdfd50b4cacaa67ae1',
    'chrome/browser/ui/webui/crashes/crashes_ui.cc':
        '2defa857a9097b9c8b2e58d64c82e35f6632dec7cc07c19d4e21cbc09484e228',
    'components/crash/core/app/BUILD.gn':
        'cb122c141b28587f88075e6f932462094735909afa7d0862158ddd918a47dca6',
    'components/crash/core/app/client_upload_info.cc':
        'be7cd5f760c1a3068dedfe05b2d8c1528738a51217004d6faec6d2501f555693',
    'components/crash/core/app/crashpad.cc':
        '38da9994807da86ac383176601dc8af074cb1c2c7f15afbed8165d257b491170',
}

BROWSER_PORTABILITY_INPUTS = {
    'components/feature_engagement/public/feature_list.cc':
        '23cc89501b104dd8fcab2c8f03de6c129a2bd37293e872c53061fe7f579bbae4',
    'components/viz/service/display/direct_renderer.cc':
        '4501f4772309e50b65f7d564a11375919200d19f00a7f07edc8bd001a539f03c',
    'chrome/app/generated_resources.grd':
        'b2b049d0baf52fb29923612c7e6fc4fc90c6a87b7f73ce0898c7fd080182f699',
    'chrome/browser/enterprise/signin/enterprise_signin_service.h':
        'ccc8f94883461e730f1bcbecb2cefaf672e86e5c07ab7cb85d2c0ba698411c2e',
    'chrome/common/chrome_switches.h':
        'cdee5caf5f25ea1480f05d5f97b643d84721d8e622f4fa5adbe359e7b2994e40',
    'chrome/common/url_constants.h':
        'b973ac413c32cf8c1dd8f1e7474c3b4d04c4105f898003d79bbacd055dc11c58',
    'chrome/browser/ttc/resources/BUILD.gn': '3358ce417a63310f9d93bfce89bb617866f818b6ed92433f51dfb3a8342b0c74',
    'chrome/browser/enterprise/BUILD.gn': '359affd09031ccf8bf3e3e46ca18f07c8e2450d2012e17030a0edcd7f02a7e3a',
    'chrome/browser/enterprise/signals/system_signals_service_host_factory.cc': 'fa9e6de5461c2a869f2b175a185514772c479eea83d125eb660371cc41fc7e99',
    'chrome/browser/enterprise/signals/signals_aggregator_factory.cc': 'c658f4c8d4c2231f35864210142897be1a7cd94d469e18085261155038a8e587',
    'chrome/browser/enterprise/connectors/device_trust/navigation_throttle.cc': '539b52d1f8c4585dd9265c55b373e586734d973937de1f16cb3962dc9fd4565c',
    'chrome/browser/ui/login/http_auth_coordinator.cc': '471e5368d8adb4386833e1c0d32669cef0a0cc0f66e458ee625a10e8e97cc298',
    'chrome/browser/ui/login/BUILD.gn': '46f96348d4dad4c846fd7b6c553ea04b7a30bc08a48152a9c2feed3b9bff25e7',
    'chrome/browser/ui/webui/whats_new/whats_new_fetcher.h': 'bc78f899b88544d675f4d7b425fc7d40a3e460cf78fb07f2436319b226d7edd5',
    'chrome/browser/ui/webui/whats_new/whats_new_fetcher.cc': '1080f4ac3103b62e1747273265ec088c354f15e853a8168910bebc63717cbfeb',
    'chrome/browser/ui/webui/settings/system_handler.cc': 'a28579e912d98b5e24943103ff879d9bc8da8b67444c3ffe68894665e8da456b',
    'chrome/browser/fullscreen_linux.cc': 'db30084ae4deb98c2c3ccb792a681699bc44115c284412a46cf0ed460340290f',
    'chrome/browser/policy/BUILD.gn': '3b895ffa01162c81de96efcac01edd013a87545f6017821f24e9d4838eadb1fa',
    'chrome/browser/policy/policy_path_parser_linux.cc': '02ddb8f458b5f68b4b9fc9476a92879f297b5f24759474f32c7e72459578ac71',
    'chrome/browser/ui/extensions/BUILD.gn': '6035ef08437a84a20553e47da21d0a9e058c6d2be568e6ab2cfb8c51871e9d19',
    'chrome/browser/ui/views/apps/BUILD.gn': '5cd0c165803d31416bb36959087ad1a1afb6836b161e4bb5e5d5d9712ec1d502',
    'chrome/browser/ui/views/web_apps/BUILD.gn': '161ac143309f98fdc98e45601a9b54dea94291c15ab382c218d2d2e549c4e038',
    'chrome/browser/renderer_context_menu/BUILD.gn': 'a3b3a9ccfcac5ad98a9ebdd6292a4179e2167ae6caa526adad5d10ac2ab4b8ae',
    'chrome/browser/renderer_context_menu/render_view_context_menu.cc': 'b8366bc9cbd1b442d9fea41f21614bfc08c5406c4ee9b73d1b394db9104c9e7e',
    'components/supervised_user/core/browser/supervised_user_utils.cc': 'c2026be269efad976669b471c6ed23c81f77056edafb6a20f6e842612426660f',
    'chrome/browser/ui/webui/print_preview/print_preview_handler.cc':
        '7bb031b88a851a46a990059b53d0d08522231af1af1742ed9a4c29298db3a7c6',
    'chrome/browser/resources/print_preview/ui/destination_dialog.html.ts':
        'c51e0d9c17b2d9e74f94fc2e593b0be376e654b8080d20e6daedbbced80bf8a9',
    'chrome/browser/download/download_status_updater.cc':
        '14d689125c5e9ab5ae0b7adb0f20919e35284b5bce82ab7b48f86b75b57e45c4',
    'chrome/browser/icon_loader.cc':
        'bc7f4f37b04f7cff1d59a5b42d8f497a7295086aced44c30907f700d4f11444e',
    'components/storage_monitor/BUILD.gn':
        '51636bd6206795ffe5dea916ecc0b0acd8a3b0c0c9793a21da8986c9ff25e04a',
    'components/storage_monitor/storage_monitor_dummy.cc':
        '88e22a37ab5a57035c0520896d60feafae8ab0448bb4bd1d0e00a3effe729248',
    'chrome/browser/extensions/BUILD.gn':
        '916f5e07c960ddce9b5217537ad85172b29b0886c36bca2384bf833b43ec9370',
    'chrome/browser/memory_details.cc':
        '5b606c33ee77e25196aa1151d5881ad68dbe79745d3f0c60c8e49531c75f17e2',
    'third_party/pdfium/core/fxge/BUILD.gn':
        '97405d7bd4600ac483edbdd13e612042e3a1c203d9d563a0fc622097f9685d92',
    'third_party/pdfium/core/fxge/linux/fx_linux_impl.cpp':
        '11e1d394f091c468cb10d7fc5d1a351970be71c37d465e2661ca9c5a9126faeb',
    'chrome/browser/notifications/notification_platform_bridge.cc':
        'ab2c9bd2595b0df00725a82554618138be925cfc84cd079bcb1a3ae48332aa97',
    'chrome/browser/notifications/notification_platform_bridge_delegator.cc':
        '5bce5f1e66103a187a8a5c5e7b15d85d12d741e2a228e4bdf6a82cc7f44cf3b3',
    'chrome/browser/platform_util.cc':
        '4764365d51780b5040c2229507e57e3326f36f6c696158d99a84c8e92e639b68',
    'chrome/browser/status_icons/status_tray.cc':
        '3506dd39f6d0f85ade01f803f4b6657b7096f6d6ab116a3447f58b2f76dbb26e',
    'chrome/common/features.gni':
        '22661d931506b49611b6844c0d01c21b7a2750a7062cc9f345cd51c8d84a8d84',
    'content/public/common/features.gni':
        'a2519bb334d90af62a7b67e297cb1922e2d2720f9389886984c09e5a803bd70c',
    'chrome/browser/first_run/first_run_dialog.h':
        'b28ddce10264a448a68e0c751403364791ddc1d90cd97f8e9d0293165ab5d04c',
    'chrome/browser/safe_browsing/BUILD.gn':
        '700c5656287a7bcef51ece7afd4406fe4099ef29dbe0688643920464644c5bf7',
    'chrome/browser/ui/passwords/BUILD.gn':
        '7fc589d7acae402aaade9f953d9c1b0c33b8b2ffcd0c4ebda9a265cb3e67c77e',
    'chrome/browser/ui/views/profiles/first_run_flow_controller.cc':
        'fbbf96761688bb70d29c62ab9d16b8fd1e423d2328bd05557f49b6906866b085',
    'chrome/browser/ui/webui/help/BUILD.gn':
        '34515ae3307aa138e17ce433b2eb1383ccd7d69617f81a99cce621cc69af278e',
    'chrome/browser/ui/webui/settings/BUILD.gn':
        '47d51926d9ee781fbfc2c7f2efc8149e594e4a0fdd265be239e18bca075a0c0b',
    'chrome/common/safe_browsing/BUILD.gn':
        'ef5c7d120e340b97d1398b12b1b31d8d24a10bc2de243ca6dc7c60aba726b3b9',
    'components/autofill/core/browser/BUILD.gn':
        '9e3e823e1eca815c8d2deed1e10a963f1aeb2b3467f9cd6c6131b260ef0583ba',
    'chrome/browser/download/BUILD.gn': '098ff34cb4ce0aef250f639de8f2f7c0c3d9bc6c3276620d219c3b858711c6cc',
    'chrome/browser/web_applications/icons/icon_masker.cc': '6d79c4bc8305c242555bb5c566826073eb9ea0a405a64ea84d6a9283a089129d',
    'extensions/browser/api/system_cpu/cpu_info_provider.cc':
        '51365aec6ab913524c5b0293a9aebbb9f40b593dc67b194b20b11c14f6c6de39',
    'chrome/browser/extensions/api/messaging/launch_context.cc':
        'ae99ac445e9811f0428fb8bab3c5f4df18ace0ecb5801b991e90005fce2c5076',
    'components/payments/content/browser_binding/BUILD.gn':
        '6ef8a80d5c21d36cabc8f2aca2d7e721f76c70bd6d2c145c132d609419a0d52e',
    'chrome/browser/media/router/discovery/discovery_network_monitor.cc':
        '927d163ba9048c2bac50ff2d95d0521e6dbb624e2a1634dc236b74eece91ddb0',
    'chrome/browser/browser_process_impl.cc':
        'e2e9f2234b2009f0aace7834aa40907bf0440cf61b6a13e148b8c7c16006a52e',
    'chrome/browser/first_run/BUILD.gn':
        'ef5bd8b1e41f828cdb3ac333d1f57fb4d18a31cd91f299e4d54d915add72baad',
    'chrome/browser/ui/profiles/BUILD.gn':
        '2365ce56205379f3c0632604c487ad6642290e16d916f59b6b7e2d32f23991a4',
    'chrome/browser/ui/startup/BUILD.gn':
        'f085a14fa07266d4ede0fa45be222a7a9d0ebcf5b9e7e1347d7808e5ce5736ed',
    'ui/views/controls/webview/BUILD.gn':
        '1279d80011d980ff1e724c8f1b2fa3e731cefa19e0071aa830cf7078cb5e269d',
    'chrome/browser/ui/views/BUILD.gn':
        'af0bfa13a93114893b05b9d840c423c4808df47895ab818e21809e704d41db5f',
    'ui/views/widget/desktop_aura/desktop_native_widget_aura.cc':
        'd8bf6cdcb80694e5a6c29e324f172410da622de2e4014205660a359ba1476e7a',
    'chrome/browser/ui/navigator/browser_navigator.cc':
        '0ffd6ef11edb90dc3d79a2d48cdd2589838285aba9f5edfe8f24d41c10b07e35',
    'chrome/browser/ui/views/chrome_views_delegate_linux.cc':
        '85c62502312119d295c94c4581ba0b7cc00401a55b378a4268d9ea0e8a6a01f9',
    'chrome/browser/ui/thumbnails/thumbnail_tab_helper.cc':
        'f9ac817b2f093dbf1c20d1ce11bf93b1b5dc2a35a83d8118568f1a6729c0685d',
    'chrome/browser/ui/thumbnails/thumbnail_capture_driver.cc':
        'd522c113dba7c51956422ad0aedd7b2a2b8c56b449caa1fb95e1137796480207',
    'chrome/browser/ui/views/frame/BUILD.gn':
        '2f9ca55038455b360a198af6dd7ddb933aa4264168959f46323b112010d7b595',
    'chrome/browser/ui/BUILD.gn':
        '41ed3018c94636449151d0aa4935e8deb670a7321056906212ceeb925e26238b',
    'components/regional_capabilities/regional_capabilities_service.h':
        '6a4a7426af8984df8222b900215ca851563b332583f5394acd98b91e437b66f8',
    'components/regional_capabilities/regional_capabilities_service.cc':
        'af6b14506bc0d6459d1df2a0c70e8998571418b2e00151f3fc69b23ed1db0d6e',
    'chrome/browser/ui/webui/signin/history_sync_optin/BUILD.gn':
        '747435a44de1fc9d6f2dd52d58b666c9c4c06bb8391ebc28aee9e1393a0f633c',
    'chrome/browser/resources/signin/history_sync_optin/BUILD.gn':
        '100b3351b216f7ffe85c49c30354ed6cadeb4e13b958bda83b3a18cd1942b8ea',
    'chrome/browser/resources/BUILD.gn':
        '8e268766194c7444de01d13d76dee9e0dc4c0b6bce9205b3a8399cecbad3d023',
    'chrome/chrome_paks.gni':
        '7f0e9229c5d83a80e640387259b6b8942a9b8befe97b07308ff71439df838c93',
    'chrome/browser/ui/signin/signin_view_controller_delegate.h':
        '7dd6be23ce3ee0495b228947b1aabebe750b1d43a5d675ec8acc3d2136a53677',
    'chrome/browser/ui/views/profiles/signin_view_controller_delegate_views.h':
        '2507f4c05bc6306db2231d99c15fe6bec221b59330bd4dce42cb5571dd1ffa54',
    'chrome/browser/ui/views/profiles/signin_view_controller_delegate_views.cc':
        '7efc92a90184e5b65b29b1b969fbfafeedc2419204ec76f218d0409879a140f7',
    'chrome/browser/ui/webui/signin/BUILD.gn':
        '22b9a77372f684cbadb5203e8e07f05fdb245939ac1db6392fa1bea390a84c48',
    'chrome/browser/ui/webui/chrome_web_ui_configs.cc':
        'adb13c29f5a9136bfd93c0d550fc8ef39464ad329df649bfa3b684d09c059510',
    'chrome/browser/regional_capabilities/regional_capabilities_service_factory.cc':
        '6af2758f2361c0586e884b72fa34fe2811e220a51291c9a731e915c92f0c89f5',
    'chrome/browser/regional_capabilities/regional_capabilities_service_factory.h':
        '7c83ea3f4a56e9d10cbe9853c0c915d75642558915721e9dcc8e6402f92fe2ec',
    'chrome/app/chromium_strings.grd':
        'a8fb46cd865b6b7fbf829da098e98c6833b74bdcf2522c78183c30dde2cef942',
    'chrome/app/google_chrome_strings.grd':
        '30b96608c3aa4b3e4279f2ada46e6470fdc9278896fc621ba3c18d02e74eaf85',
    'chrome/browser/about_flags.cc':
        '91b24ffb09c07af45803750dafaf18e3997ce8f08e09fb1e7112a46eb3520d6c',
    'chrome/browser/policy/chrome_browser_cloud_management_controller_desktop.cc':
        'caefe26c0a5530be4c84168d6ae528cbb7c523031afd99ec01dfc0f212920b75',
    'chrome/browser/ui/browser_commands.cc':
        '8a34761a705c08dbe509425446a634c79a80e88a6c38da80378ec37563303865',
    'chrome/browser/ui/browser_actions.cc':
        '0b98fe5ab5424a2545550300e2acc035331415e6a75f71b510d2aac9f1dc0c7e',
    'chrome/browser/ui/hats/survey_config.cc':
        '3b90754675d82620d533dd17d3925b0abe405aa658122bb9dbcddb1cd8e7f84f',
    'chrome/browser/ui/web_applications/web_app_ui_manager_impl.cc':
        'bca4fe68b3e257115afb9cf0011f0868f3b31aa25f3459b093bb6d39c1d28fb3',
    'components/enterprise/browser/controller/browser_dm_token_storage.cc':
        'c62a21dab73a9374dffbc2600152133af8f4a34767da64ada0c9d39d9f979cf0',
    'components/enterprise/browser/controller/chrome_browser_cloud_management_controller.cc':
        '5723d08916c45e2f8b5762b4cbe96a68e08b7fbe59673594ed303530898d33a1',
    'chrome/browser/chrome_browser_main.cc':
        '6386e69814d99b3ca0f3f5d778635f5225c8a4d0810b892f552170add01f0dc3',
    'chrome/browser/chrome_content_browser_client.cc':
        '4f2f0ef517ccbddbe7662d05f87d097c4fdb4122a5439886e63e622c346d6061',
    'chrome/browser/downgrade/downgrade_utils.cc':
        '930d9e875e2a29f985997683343f121e600220685663872caf589e5ca158ee4c',
    'chrome/browser/downgrade/user_data_downgrade.cc':
        '4a35b593831bad96fb917d3243af1866764b9d6d67258b3aed24f223203ed2c9',
    'chrome/browser/global_features.h':
        'f2d0bff96e2fa7f6762de32dfe0f0b1c6888e5f7d9f09eedde589aac40cd48c6',
    'chrome/browser/ui/webui/chrome_web_ui_controller_factory.cc':
        '111870c75e4476800a2e82c2a4321908c6eb391bd1e7956f10e0101e0338c993',
    'chrome/browser/ui/webui/settings/shared_settings_localized_strings_provider.cc':
        'eb77c74507caf0a15202be1271a8a0657fb1141f9196b71d96c6500205b2a181',
    'chrome/browser/upgrade_detector/upgrade_detector_impl.cc':
        '41e13dc78268bde2d644ed7029d41243bb477034766b7626bfbf7af8dd7d49bf',
    'chrome/browser/upgrade_detector/version_history_client.cc':
        '7d015fbfc3695504eaa544dcccf617931b3d23f8b327aa5fa1bc39127ae6aaa3',
    'chrome/browser/ui/tabs/tab_features.cc':
        '294a0eae1399a427dfca68916cf3eab75fccb4ce7ef2460db9ee60a97bd6c6aa',
    'chrome/browser/ui/tabs/public/tab_features.h':
        '742762c72fd6556390e9adaf9641e214cd455831ae63ddbea331c707807d97e9',
    'chrome/browser/ui/tabs/BUILD.gn':
        '2569f280913c9781b42dd7de12b4fe96fbafdc4be33dee6484fd02e5d284946a',
    'third_party/hunspell/src/parsers/textparser.cxx':
        'eef31dda858d9ae0ddd160c377e7b8942186452e15fe72d77e69fa3c4098ef86',
    'chrome/browser/policy/configuration_policy_handler_list_factory.cc':
        '061861561acf10bf40c196dbbc93fa327cccb2594227fc4a416cf2ac5a1bf34f',
    'chrome/app/glic_strings.grdp':
        '3e2a69ea45e85126bce46629ec4dbcd884d13917128361bbf38c377516a0f692',
    'printing/buildflags/buildflags.gni':
        '54929acb35ed9533382e2dc31774af90bb9f564e140224e82e6fd39a257e58d4',
    'chrome/browser/ui/views/user_education/browser_user_education_service.cc':
        '6d7a34389a42df9e8c7a18ece1b5265226564bc85ca6fb2dc7b0543de7b0d66a',
    'chrome/browser/download/download_commands.h':
        '8a2c3cbd3c0ea4b3156e9c64a5c7d82790715c751adf38e45c9c5db4c3c563e0',
    'chrome/browser/download/download_commands.cc':
        'f8ea046b2cbb7a658946bfd89b3c9add7edc1da4af109c8f19af5237fd97c67d',
    'chrome/browser/ui/webui/settings/site_settings_handler.cc':
        '84ccd690ad267fde92bcbe3dabe676ed840d02e0bb06a9b2117e8afdddefe80a',
    'chrome/browser/ui/startup/google_chrome_scheme_util.cc':
        'b265e317bd954dcfa9e21897d96a2423054554589ce38f3c426e8127f7529095',
    'chrome/browser/signin/signin_util.h':
        'e9553441001dd0adaf50c81e902fedb7407caf74f67e36cb195884cb943e57b1',
    'chrome/browser/signin/signin_util.cc':
        'ce5b1efeec03e1fd4a83abb831417a46fbcb08e9fade0a45e03b77f233cd485c',
    'chrome/browser/ui/signin/signin_view_controller.h':
        '0098ff8bdf6645311af50795bb7a89eb1724539557a09bfbc49cbeb22d8999b4',
    'chrome/browser/ui/signin/signin_view_controller.cc':
        '705fcefc0e1ac30e4666138a03cf146885644a3ae1bae8df8346d30270133659',
    'components/supervised_user/core/common/features.h':
        'cce436380df7ea26b2a63270ac53cfe7eb32bcf714e87fb0bab1453f1ff9f5d0',
    'components/supervised_user/core/common/features.cc':
        'ec69321d038cdbd2831c283edb7295e7b322e993cafecef4a3e8be6361a19a36',
    'chrome/utility/BUILD.gn':
        'd87297c3d6f9e2fe32e029cb01e97db9e5644277fb5a3ab611ad3be6515497f2',
    'chrome/utility/importer/firefox_importer.cc':
        'e649f020d8a66e12d5feb043e760a57f35cb3c46d5240d2437b9eba5a4c3c43c',
    'chrome/utility/importer/firefox_importer.h':
        '1b05674b079aa86938c0b808fdccd7d7ac9c64602ad7e21596df22ed2c0069e2',
    'chrome/browser/importer/importer_list.cc':
        '3bbc0f8a3c747fc24a85a4582fe5646e1f419717c51b887f06c9551be71f1abe',
    'chrome/browser/chrome_browser_interface_binders_webui_parts_desktop.cc':
        'e5d04b6ac06b1ddd1a9337ebe11dd5616bbfbba855ef763b01fd23af841ae2bb',
    'components/enterprise/net/content/enterprise_proxy_tab_helper.cc':
        '9827f7772575a4eac8ae962f36a280a90d0e9aaf242d3afa564e02161262b564',
    'chrome/browser/ui/browser_command_controller.cc':
        '05d5c4d3d6fba59dd86e53e29de072bd87f172bcadedb45badcd912c74f20a7a',
    'components/webdata/common/web_database.cc':
        '260e5db1fbce6e4c9263d405039c440a8d48aac2df0bb79fbeae42db33d9c92a',
    'components/browser_actuator/internal/transport/proto_stream_client/rust/stream_body_bridge.rs':
        '7473fdafa5f147b4f14fa1d885b5a6ed8ef0a608659e70060fa8d490c8b1a5e1',
    'chrome/common/extensions/extension_constants.h':
        '1e48043ddc3a1435198f7d9d66d71465a0905fe02c2113323697181da567cb4d',
    'ui/accessibility/accessibility_features.h':
        '9af87658ce231def82c0818eb8a53936a561a14f6e40883b52aeb2740cd2e616',
    'ui/accessibility/accessibility_features.cc':
        '0a0d7ea32a48a36dbd9baef2811de52c62e613ad17d75e5b29fcbe787b11c2bd',
    'chrome/browser/new_tab_page/new_tab_page_util.cc':
        'dbc6a7b1d7d350bd5fc8bf7220ecb7a86558ddd0e1f0515bf25501779b9048d6',
    'chrome/browser/search/search.cc':
        'b66916968bf8dfcdb3d096698c6d7eff73ced221a0ed2155376ee792b9e59f54',
    'device/fido/public/features.h':
        '1aaf280b14a3021cd81287a85a280a6c0fd90e60d11d5293d7d3e3dc2dc32c92',
    'device/fido/public/features.cc':
        '909b06778836e392a2d91c881b687fb4b565177d546debe9f97b95bcd31a9cdc',
    'chrome/browser/webauthn/password_credential_ui_controller.cc':
        'dcf54556517d42a8cc1c1229aecc334d33d3f8a1668fd78c8069292be805295f',
    'chrome/browser/metrics/chrome_metrics_service_client.cc':
        'd6d695cebd26c69419dfb0858d38ea3ea2a70d4c9d8dfc1ecc0513fe82c53965',
    'chrome/browser/enterprise/net/enterprise_network_auth_service_factory.cc':
        '52442d2c8a6dfce90ba5286ecbd10e31800672bd9f561b5832b0782631570f8c',
    'chrome/browser/enterprise/net/enterprise_proxy_error_service_factory.cc':
        '832a38bc695fca5b6234f9ee78cca6469519e2ec9131769a1c241264457dbd8b',
    'chrome/browser/enterprise/net/enterprise_proxy_service_factory.cc':
        'd916b174af25ab57a1defa0ae07413248081f4fda07b32df3fa785373d8a1172',
    'chrome/browser/enterprise/net/proxy_error_utils.cc':
        '0c64f5f1c11b8138f7a2a6a82674c4b0edd6fe0f4af57505c4cdfa8ca4176d6c',
    'components/enterprise/buildflags/buildflags.gni':
        '7e68ca21ed93cd845737bb05fc701d3fb7f78a7745ab2d1dbc3924a6ec4517ee',
    'chrome/browser/ui/views/frame/browser_frame_view_factory_views.cc':
        '5b397f16bd03755efb62e9c9470dba6655a6e3871aaed8faa62090e2be463c3b',
    'chrome/app/certificate_manager.grdp':
        '90c880e178518e73d97987338457b26824967e1cd0ad4549d992287a98d66828',
    'tools/metrics/histograms/generate_expired_histograms_array.py':
        '4b6bd5cc2af6bf8d197fcea12ee42ba87944d638c3eff6afcdc07b136b1d8abe',
    'third_party/rust/zip/v8/BUILD.gn':
        '1082e4af066fc171705cdddf0d21adbb4bb1b1d9fd448c57e95fb16686029b0d',
    'third_party/rust/chromium_crates_io/vendor/zip-v8/src/lib.rs':
        '7c9533ec65d8b49b2fd2cb5df70d879c6fd9a909f1421dcb23bf685336c02fe7',
    'third_party/pdfium/core/fxcrt/cfx_fileaccess_posix.h':
        '203ea3194bf252a4e818de055f7b5a7ef1a3bddbfce33d2e8c5f8506b9a5e4e3',
    'chrome/renderer/accessibility/read_anything/read_anything_node_utils.cc':
        'bddbe481e06866d2ba59a3c2b9a8838c874520669c57ec28203542bf69fec429',
    'third_party/federated_compute/third_party/protodatastore-cpp/src/protostore/file-storage.cc':
        '3f198c774100d4bef634fa9a623fff92b4a4c3de85432ccd7ebc6af86b8e3eba',
    'third_party/federated_compute/third_party/tensorflow-federated/src/tensorflow_federated/cc/core/impl/aggregation/base/platform.cc':
        '9ffc5141728f3e19e0ecfa1233c6430a09c6ec8e6bd9abbd7be815437c018276',
    'third_party/federated_compute/third_party/tensorflow-federated/BUILD.gn':
        'f817109025d402e14fc6b8e4768accb460fd978416b361529675124a7e54963f',
    'third_party/federated_compute/src/fcp/client/opstats/pds_backed_opstats_db.cc':
        'e75964bfa05b32fea1166f9c71113f4b05dc67bedce49a7e213fc227058052ac',
    'third_party/federated_compute/src/fcp/client/fl_runner.cc':
        '6ec889ac31194229e470255b9c7c47fe78aa3518a684f618c5d6de63e8254c81',
    'third_party/federated_compute/src/fcp/client/federated_select.cc':
        'e642778032a18ed2b13d16b0d6927d9f0f87c1cabd5f9ddbc2d4b830bbf2afb6',
    'chrome/services/reading_mode_metrics/BUILD.gn':
        'afa8e79d970d29ddfed132d760580f447694f556a2ee3bf769066ddd14657bc1',
    'chrome/services/reading_mode_metrics/reading_mode_metrics.rs':
        '626b6236006e6df645efaa051bab942fca1e0f488e10981ebbbdb453b05d4162',
    'chrome/browser/ui/pdf/chrome_pdf_document_helper_client.cc':
        '7dbabad1d4180e6738ddf9ae5432f125c7352de9dfff7652cc4507e21a1d34b7',
    'chrome/browser/ui/pdf/chrome_pdf_document_helper_client.h':
        '9a42d1d049d2a471fc956be429064fd5aa29d5033198f18d10a62e59c05a0c2f',
    'chrome/browser/diagnostics/diagnostics_model.cc':
        'befad0df30c10f6940ec8970a3f7dde90a27363fba5cb40b32c119927c10fea2',
    'components/metrics/debug/metrics_internals_utils.cc':
        '347750659172149f4c2cbc10bd1ef1fc48d9fe5c5ccc74f8017c355ae26b6da5',
    'components/devtools/devtools_pipe/devtools_pipe.cc':
        '3efbe1ed737bff29d04c6effac2f8e98cd4a79653df609773ea5176c52de47a0',
    'chrome/common/extensions/api/api_sources.gni':
        '282e2ef5867e6e989ae200936b9e149947a3ba850a5420b0a0453cb9a7d25e62',
    'chrome/browser/ui/webui/cr_components/most_visited/most_visited_pref_observer.cc':
        '9c56f76ab863995366440e70c9d34fa2443d6faa23202a60801a611b6a397e83',
    'components/feature_engagement/public/event_constants.h':
        '4a7e20ee88757f55df2cc76ee71306935f62146c302079b5375dbf5c9f0edb6f',
    'components/feature_engagement/public/event_constants.cc':
        'db614ec57ddc99244827e7f9cfc89522d93c19318ca362e1834a1fc266cc74f9',
    'chrome/browser/ui/webui/user_education_internals/user_education_internals_ui.cc':
        'ad9b266020e3cbbbcfdec1c3ccb0a27e4f10e4b06bf4fc5bbcac70911ea69be2',
    'chrome/common/webui_url_constants.h':
        'a15428153e6b2599a7893be98182ea0fd1428e6ad59446fa7207b1bed315e8e7',
    'chrome/browser/ui/web_applications/web_app_dialogs.h':
        'f29e13c6ad3c4b26bf78b42a6715507c7247b45942962dec02a15894e18742e0',
    'chrome/browser/ui/sharing_hub/sharing_hub_bubble_controller.h':
        'c92b0d3b781484e02197f22f330a224719aea50c812353f9bc1ddc43242523c2',
    'chrome/browser/notifications/notification_display_service_impl.cc':
        'e98a1758a8e3438be8835fdb83a04c10617b60d2d3b10117dd3bb321d295fd18',
    'chrome/browser/performance_monitor/metric_evaluator_helper_posix.cc':
        '7916d3b8e42baf8c19f5c1430564848331e182e4d281472dc8c905238994500a',
    'chrome/browser/performance_monitor/system_monitor.cc':
        '5a4a839caa0de7b5500d6348d074a4c2a16ee14a8b634b302e54443db6960c01',
    'chrome/browser/performance_monitor/BUILD.gn':
        'def933d15cacf46206e8fc3b6c6477b35d77c1855023b75d0f31524c200590df',
    'chrome/browser/process_singleton.h':
        '54a171c9b1a46604ff2a98ae414b2e8db5932d7856a0da5af734ae06f830b89e',
    'chrome/browser/BUILD.gn':
        '42332ce00bcfae2c6f57eea25149cb873334a2f65238e96c2572949950c714d4',
    'third_party/sentencepiece/src/src/filesystem.cc':
        'c72a5b72425bda2994c14f1d666860e187f1e1a300fcd556cfaa2ab36c03b486',
    'third_party/sentencepiece/BUILD.gn':
        '9c000a85e9109dab8a13e2a98aee57bdb071740637856c2dc4b7f5d256605cec',
    'third_party/hunspell/src/hunspell/csutil.cxx':
        'f87ade9d3c228396e78e30567c3ce93ed386a1f0830c6061ad56409736e34181',
    'third_party/hunspell/src/hunspell/csutil.hxx':
        'a464907e232e3b00e393b6be3a27e9d5b58e885c7a5e1784e9857f28efc4001f',
    'third_party/hunspell/src/hunspell/filemgr.hxx':
        '01c89d94105d078dbb46b31758df3febbd7c4eb2c20329afe4d021997f6d44f4',
    'third_party/hunspell/BUILD.gn':
        '94a587572c0a5b41bd4b80ac75b97074d1d77dc1edf83efc2062a3184bddf86f',
    'components/pdf/renderer/pdf_view_web_plugin_client.h':
        'd170019033521bf336318d365331a5050776eca95712208ae21707e7c00d3973',
    'third_party/pdfium/core/fxcrt/fx_system.h':
        '3a3deb8c623b39f735bf9547a2a84e9942cf67479f29d9e6b29c6736c4162d0d',
    'third_party/pdfium/core/fxcrt/widestring.cpp':
        'ea764e156dfc1741869272678b00f8250d01486b74dabf2bd9b68d474fb36fb0',
    'third_party/pdfium/core/fxcrt/span_io.h':
        '7a11d69ec517c8b21fca182ecf888e7d42d6f761fd698b85ddc029f2c13c13bb',
    'chrome/browser/media/webrtc/media_capture_devices_dispatcher.cc':
        'f611f6795abd3e112196e523abdb9db345c5b161752c39edcc6922b61549b034',
    'chrome/browser/media/webrtc/webrtc_text_log_handler.cc':
        'fcad2c2caf377812d127dc729c11680cac40a4f36da6166290381281fd6177f1',
    'chrome/browser/extensions/external_pref_loader.cc':
        '69a2017075fd5104912c0a5ac00aa346ad0de609278791cffe2837fc53b36e51',
    'chrome/browser/importer/firefox_profile_lock_posix.cc':
        'ad54b231e927950954387c85a1bfea72231f2fe4915c8d096c5e95842c407621',
    'chrome/browser/lifetime/switch_utils.cc':
        '304ed27bf406ed9cf6d7648c027fdd5654eadf8cde2bdd611e0c5f55dde9bdc2',
    'components/signin/public/base/signin_switches.h':
        '217c22b833131251d0105474d0c0cfe25395742eb31e92c6dedbe809376fb17f',
    'components/signin/public/base/signin_switches.cc':
        'aad8bb3eb88e65ff2fe972b6b8f7439ba3fb4f95768cf333bdb4f84ede563569',
    'chrome/browser/ui/webui/print_preview/pdf_printer_handler.cc':
        '50b19d2189401e5ec20c5bba65499ba52e6f4684b0d45799d09a8edd62ea8078',
    'chrome/browser/supervised_user/BUILD.gn':
        'a8b2dc2adb90d62cb8b60120b8b8bb4a131b5c53b8caef04adeb33998ed57d32',
    'chrome/browser/supervised_user/supervised_user_google_auth_navigation_throttle.cc':
        'a108c5f660d1763f73a3f47dc468980a4a685e53de68257c49343f164e1b790f',
    'chrome/browser/supervised_user/supervised_user_navigation_observer.cc':
        '3ea02bfa72e794764c186a6d466936a607e7562b4d1f17cdde7be4b16776234c',
    'chrome/browser/supervised_user/supervised_user_browser_utils.cc':
        'b234063cbfff621aff9bd6cbf5c108f6526dfed80ba9230d5083a02913b7c953',
    'chrome/browser/supervised_user/supervised_user_browser_utils.h':
        '143acdf2a2f198b7c9cc97908ac5e781d6793ba44d987a2650feae5310d8a963',
    'chrome/browser/supervised_user/classify_url_navigation_throttle.cc':
        'ab2ad91857a6d4e47998d1749079989344b3d40dbdc70783fc75712d4823e333',
    'chrome/browser/net/proxy_service_factory.cc':
        '271056159f2e2a744c4363e0f1a68e0632c0a2e6133151ca7534d1bb06118ccb',
    'chrome/browser/web_applications/web_app.cc':
        '16d6cfb8460aa6e55938f2f8931196c4af33489f461da35f5e39f0dff490f62d',
    'components/browser_actuator/internal/transport/proto_stream_client/BUILD.gn':
        '94687f3e44112a397c020894b48d09b21f1a0b8685a74938ebab31230912c94d',
    'components/browser_actuator/internal/transport/proto_stream_client/rust/stream_body_parser.rs':
        '4965979a64b6f37431057fe4643edaeb8423514afd12aa450769dd02c004c652',
    'components/pdf_strings.grdp':
        'fe39f3f8794cc024cb5846316806871a3942e3665120a8b0a8ca31d23e7141fa',
    'third_party/pdfium/core/fpdfapi/parser/fpdf_parser_decode.cpp':
        'f4cc7d5f244f21a26106d41f1a803d644267140e17045fef74968c6e2b669def',
    'third_party/pdfium/core/fxcrt/BUILD.gn':
        '92692675c1dde6dcee2f04b84bcc263453ef5dfc0a5c8af2c5257f84188dfd3f',
    'third_party/pdfium/core/fxcrt/fx_random.cpp':
        '166728413f57a4703e4048429e44d8bbcdd688f860ffd2d3b8456f5e216e8c3d',
    'third_party/pdfium/third_party/BUILD.gn':
        '21c4ae1ff05f4491cba43effddf97c794d537092078d8f285650db75db13bd19',
    'chrome/browser/shortcuts/icon_badging.cc':
        'e0a755d68ebd80e21517ef712f9f7b179126eb0dada54db98769fb2e01c56295',
    'chrome/browser/web_applications/BUILD.gn':
        'a3b0795feab5aae7d1e74d6639146015333bbe1d2e61937240f941c5700770c0',
    'chrome/browser/web_applications/os_integration/os_integration_manager.cc':
        'b492912393ce68c7c6e634f6d3613328ff3a8843108e8a700b44c24ced789e0b',
    'chrome/browser/web_applications/os_integration/web_app_file_handler_registration.cc':
        '360bfe61d073709e16fe47b81e493a4444d5ebba1b7d946bb4ffaf0fff1bbe6e',
    'chrome/browser/web_applications/os_integration/web_app_shortcut.cc':
        '811ef35274ed79332a70f08df77448a76caa2b13679690b766d9185d60aad51e',
    'chrome/browser/web_applications/web_app_install_info.h':
        'eb8286abf7f64a58442372475615ca63d71263a8e98afedefe1889aa12994cc6',
    'components/skills/internal/BUILD.gn':
        'e5d4d58c7ccd107f95f293c8db519e32bb510509356a6c2f9dd3c05fdb9fd539',
    'components/skills/internal/skill_parser.rs':
        '239ac96320dbf63cb74e0d4ff6d26c5c0e095e7f4604c4a3fd763965d8aa26f8',
    'third_party/rust/anyhow/v1/BUILD.gn':
        '0608a32f20b7df186a8949a36bb7b5692bfbe2233865bd5df7905ced28b32078',
    'third_party/rust/chromium_crates_io/vendor/anyhow-v1/src/lib.rs':
        'ea7f436f6bf4b356ff30ec922b50b40ead0ade28b123341a8de7f310311fd44c',
    'third_party/rust/chromium_crates_io/vendor/qr_code-v2/src/lib.rs':
        '13d5ff8ddba2b99a2ec72bb31d05a4c027a56c1f44632349e15f977bc7a45529',
    'third_party/rust/qr_code/v2/BUILD.gn':
        'a83c9afd3eabd512a8fa2a6922592b404775fb330c45bd0621ab763cfecfef7d',
    'ui/base/accelerators/global_accelerator_listener/global_accelerator_listener_ozone.cc':
        'fc8ebc734301b8732299c8bceba9e81785691f6d68820cc410a3e5a5ed463279',
    'ui/base/ui_features.gni':
        'c6a1f25a09e16fd76b7caf5f50978dacdc4309fd4f6ab0bcd9fb072f9f22b295',
    'chrome/browser/intranet_redirect_detector.h':
        '16033c3206a1684434e4e534b85305e92c7b9c8358b0b6a775dbe0be620df586',
    'components/password_manager/core/browser/password_manager_client.h':
        '7399cf53b0f54a68fdc566431dd43fffaccbcae9dbbe038ea014e8e3ba7c52d3',
    'components/password_manager/core/browser/stub_password_manager_client.cc':
        'eb2c0085cce63bf19743ef9c6a1c258ebb082722f23efe0d91d7a62d9d0fc80e',
    'components/password_manager/core/browser/stub_password_manager_client.h':
        '8f761fbd3a04d8fec9122ed9df2dbbe6bbbeb33bdca30c1b54f06368b8ff573f',
    'components/user_data_importer/utility/BUILD.gn':
        '8f6f231c10a7e5ea0dc1d59377f698a46810b065377d13f0f66dc359dfd8cfec',
    'components/user_data_importer/utility/parsing_ffi/lib.rs':
        '216cb97d5b8d7afbd0567a099cccd7cf2068ab303e4597ddc222af7154b5d07c',
    'third_party/rust/chromium_crates_io/vendor/indexmap-v2/src/lib.rs':
        'c8e2f1c0e488ab63d832392a83e34fa82293854bfb5ff3def8eeca9545ab2bdd',
    'third_party/rust/chromium_crates_io/vendor/typed-path-v0_12/src/common/non_utf8/path.rs':
        '4635e57d9fe2001d519cfbb198c61d6c8357f494f000ae12a00f777a7c4bfd58',
    'third_party/rust/chromium_crates_io/vendor/typed-path-v0_12/src/common/non_utf8/pathbuf.rs':
        '0be9c638bbf437aac5bf4a3bee710a727680648df3a9e21b2f0505e0a820897f',
    'third_party/rust/chromium_crates_io/vendor/typed-path-v0_12/src/common/utf8/path.rs':
        'd874afe6bbbac3f1d6ffa4e29a0f0ea82492201572ec4672bdc99a56d135f220',
    'third_party/rust/chromium_crates_io/vendor/typed-path-v0_12/src/common/utf8/pathbuf.rs':
        '96d328b13605f0f51410184edb100d24e92c7300868b4183f834d176508aff6c',
    'third_party/rust/chromium_crates_io/vendor/typed-path-v0_12/src/lib.rs':
        '03a85639c4dd7ffa8f4b83aacc88bd5b83ffe8b947ad5cf2791a5a4b1db00472',
    'third_party/rust/chromium_crates_io/vendor/typed-path-v0_12/src/native.rs':
        '2a258f179527c5b09091e61bb903c823b5eb8a8415c262b99fcd93aedb31f8d6',
    'third_party/rust/chromium_crates_io/vendor/typed-path-v0_12/src/typed/non_utf8/pathbuf.rs':
        '1dd5484737dcf43f1672882ddb25cb8f00c6799c9e219646d9a307853d3dd94e',
    'third_party/rust/cxx/chromium_integration/run_cxxbridge.py':
        '6107da948ff2f435c8d5ca0415e0eff818f78b723aac62195cb88193b8550f69',
    'third_party/rust/indexmap/v2/BUILD.gn':
        '7ab716547495d4c1eccf4018640717f04d5cc5f298a6bb49273db32994e968ab',
    'third_party/rust/typed_path/v0_12/BUILD.gn':
        'ec96823c032030b63ae84902b721c9acf4101f7457eb554181a400ea9ae20090',
    'chrome/common/crash_keys.cc':
        '8b0bbeaeaef1f6de3cd1ec954068055764e1f8f275d22f6ab8f3c37d6447950c',
    'components/facilitated_payments/core/validation/BUILD.gn':
        'f7ddc660b5ddf28d56fc201b626bcda62abfb39747b51b4f726856f00b2a2749',
    'components/facilitated_payments/core/validation/pix_validator.rs':
        '739f3c9a83f8da37a852c3fb405814910fc04230896d3ca4bd243f02cf166658',
    'components/facilitated_payments/core/validation/pix_validator_cxx.rs':
        '6effeac3b29958bbd46b16d0da870043314ae8bc29fff1cd367c0ef2eb4ea0fe',
    'components/omnibox/browser/on_device_head_model.cc':
        'f5cd890dc47f047f386664b3330df4bbf288a2fdc76945d4cd791e05520e44cc',
    'components/private_verification_tokens/common/athm_ffi/BUILD.gn':
        '8a132867c87ba7ed0ae8a33c8d03cd848169597fdbb303ca134b84b4c7a59539',
    'components/private_verification_tokens/common/athm_ffi/athm_ffi.rs':
        'af5e5aa87ad5c1db1c92da6cab7a88df668924100cbae6f214d2bb8109141a29',
    'chrome/browser/net/profile_network_context_service.cc':
        '4ea0e2949e8b9578f6f07bd625814092b61b41d7e356156289392443e1dca12c',
    'chrome/browser/resources/certificate_manager/certificate_manager.html.ts':
        '329916414b6940d0b1c6da902096a6bd8775e1283770ef17748e828a7f8ad065',
    'chrome/browser/resources/certificate_manager/certificate_manager.ts':
        '46ce31cf5856990d9d772c628c337b5415eab5a8492a3c3b3ac572ae2d9c8bf0',
    'chrome/browser/ssl/ssl_error_controller_client.cc':
        'ec986321ea6fa060bb1549c9b42fbcd74db4509c6f87bc617bf1daf55f857dfc',
    'chrome/browser/ui/webui/signin/cross_device_signin_qr_bubble/BUILD.gn':
        'f82468a11d466a790be2aa4e0eb4307692d0210d2113f0bfdf46c92d3f211768',
    'chrome/browser/ui/webui/signin/cross_device_signin_qr_bubble/cross_device_signin_qr_bubble.mojom':
        'c1ff53ffc342c920181473548ad189735dad001aa4a660c49e06664cd995ce91',
    'chrome/common/webui_url_constants.cc':
        'd0b0a5e6cbf7817eeee78a84a1a73c79c1bddcb32014ec500e0460c33a6ff480',
    'components/enterprise/client_certificates/core/private_key_factory.cc':
        'fe52c67f2ddb7678d7570614c6aaf0fdda84b4c6d277e683e983c422128ebfdc',
    'components/error_page_strings.grdp':
        'e8f4761e01b56a08de67ba1570ce2a87343d236254243f837b1ea6e9a8b4f856',
    'components/omnibox/browser/autocomplete_input.cc':
        '6b4231ebee8c62c134d408fcfaac81b75813a4950739ab35afc7fb0ccead9302',
    'components/safe_browsing/core/browser/db/v4_rice.cc':
        '22df38fc0634881a0fb0fefe8fd0ae0ef5b53f552ef9fabf41e929c607cad706',
    'components/safe_browsing/core/browser/db/v4_store.h':
        '26a32e1d00b2ecec00f9f4477dc3990f3f0e0788f55ea414092ee62f18ba4f2e',
    'components/safe_browsing/core/browser/db/v4_store.cc':
        'cd73e8441822f5f285eb95e6a78df91d9574b0bdf4f97da5a54219eb24a83264',
    'components/safe_browsing/core/browser/db/v4_store_unittest.cc':
        'c730e759b6098e5342e852044f0d7cb885e3f897bc3f25818a1000f74e08cb7f',
    'components/security_interstitials/content/utils.cc':
        'f29ba1fd1508a7257b87a7e7c42746cb11506c367b534e64f1c238935369c7af',
    'components/sessions/core/command_storage_backend.cc':
        '8c3ebfb986a762c3652f15ffc6c69d788aa9402eeed442dc0b3c17fa16b46381',
    'extensions/browser/api/sockets_tcp_server/sockets_tcp_server_api.cc':
        '9ac0b4f17ed982f886532926148000df006e320a5795731faf5407d176122306',
    'extensions/browser/api/web_request/web_request_permissions.cc':
        '38cdc431171240c69ec11e0842557dfc8f1454d57140723afc4a7076c528d802',
    'extensions/common/command.cc':
        '08fbfd2fcb94344bf70064d07a950e121fdee0047197559540c17c0d6d972de1',
    'extensions/common/value_counter.cc':
        '14cc23ce91fabc0db09a7d6865239d966c8d960ecc2f2487e12e7255a03a4528',
    'extensions/common/value_counter.h':
        '4678b921af67a86598ba5c9b128681191e55061b3250231ec12d50c4bcec556b',
    'third_party/anonymous_tokens/BUILD.gn':
        'bfccc506c92de6ba64fcdea7f1add80914100c777f50f703ac8ce5ad19b325a6',
    'third_party/anonymous_tokens/src/athm/src/lib.rs':
        '92588e3a6391c76711e4ee601152da474f116a88daa4550ed0b76d11d0f698f7',
    'third_party/lzma_sdk/src/C/7zFile.c':
        'dcdb148580ee3d7ab8bc557d3cae8741f88735eca883e569b3183a60a8e4830d',
    'third_party/unrar/BUILD.gn':
        '395a0a5cbb54ee28ebcf6fe1292b5f7dfa2cd89cbc760a1c174e8e3be6522c9a',
    'third_party/unrar/src/arcread.cpp':
        'c0d753737112caee71fb80466fb3576a33888ff890094d7dd57c6d340ffb6bf1',
    'third_party/unrar/src/cmddata.cpp':
        '1a7afeee18e6227aaac9b6efc0a3f433e613cd5c6cc688fb3bd463605c8b58c6',
    'third_party/unrar/src/consio.cpp':
        '03610e8175891799e1d14820ee79c49323ab94f41f26f26ffad859726513f7cc',
    'third_party/unrar/src/errhnd.cpp':
        'dad29080fd72f28880ae9a69fe0bab5f1d4fa22f9c466468b641e17fa196e616',
    'third_party/unrar/src/extinfo.cpp':
        '9ba146f10cf05e11559468f0f37db55962a980d03d3a72259fe33bfd31740157',
    'third_party/unrar/src/file.cpp':
        '1eb32c4a2637066154604d3e9e2ac7907942c9eaa98465e1cc82b6abe3ddad25',
    'third_party/unrar/src/filefn.cpp':
        '89aebc180eca5e2fcb0e9d8fcfdb314867fd7fb265795dc3c1ecae803aaa9056',
    'third_party/unrar/src/hardlinks.cpp':
        '4c81eb2a9f483724fc3a71ace57e66df6aede869eb10c488c17a24f77e1569c7',
    'third_party/unrar/src/headers.hpp':
        '9a6a655ea1af84f6a3e5f9c72394a4d8d08b37ecd15e64108973b5725dca8e72',
    'third_party/unrar/src/os.hpp':
        '87280efffeb96dd0f1dc42cbc35d9220d2626dd1053702e128e49149b501fb55',
    'third_party/unrar/src/pathfn.cpp':
        'fadc2e4cd0b41d5da7fa72a16dfe1ba474c29bfef0f9069f91e96dcdd9fdd0af',
    'third_party/unrar/src/pathfn.hpp':
        '4e34ddbca6fed571b5587108515f30e2cef4ac5c549911cfb104caa80a643ce4',
    'third_party/unrar/src/secpassword.cpp':
        'e723d328c40711e1704442c33003d0ff6f6a2f53a3df194af4954919413814f5',
    'third_party/unrar/src/strfn.cpp':
        'f798188caa31053a6c8bf89aa7e087fb8daa1271428dd4d9e66e61b39b8cbd9f',
    'third_party/unrar/src/unicode.cpp':
        '6cc93cfa78914be1529fa4bebddbc22fbe5c7fe84c81b5757f9874a14b2cd502',
    'ui/base/accelerators/command.cc':
        '4f41dcaf3305f67c9ad76c754644a7b41852000745196917b3f740a8f51332a8',
    'ui/webui/resources/mojo/BUILD.gn':
        '460ffd56883076062ff6fb694b5fce3ede3ecf1a87900cd66afadee57289023f',
}

INPUTS = {
    'cc/trees/layer_tree_host_impl.cc': 'ce4d5a1a1f1cd2a046cb595c84a4168e316198bc5dfa79439b27bff04d9d58d0',
    'chrome/app/resources/BUILD.gn': '6bd6ac5c252133784b4a6f207b766dae1ca058024c6a201f4cc95cc8affbe359',
    'chrome/common/BUILD.gn': '2f554ebf39f3c798b01deeadb6f54d1845f19763668702aad22230838529e798',
    'components/services/storage/public/cpp/filesystem/filesystem_impl.cc': 'ca76030394b7f8d26697c5c709d97abe462b22e459a123b300f08bfac8ec2374',
    'components/services/storage/public/cpp/filesystem/filesystem_proxy.cc': 'fa0af3b31502c198b4b0659d140574162cd5af4ca058c1566d1c12d0251b10f0',
    'ui/compositor/BUILD.gn': 'a5a5f7c08e8d4be004c1d501edb3203daddb12028a1317cceb769e5797b9def1',
    'third_party/blink/renderer/platform/fonts/skia/sktypeface_factory.cc': 'ec0fa7b3780fc4b8e6c607089475e495072292d7762dc5e91115932adcbcd269',
    'third_party/llvm-libc/src/src/locale/uselocale.cpp': '68b67471ab63fec07a8eda3861bae4acb80af9a78afd8e293a5db6d72c01892d',
    'base/strings/sys_string_conversions_posix.cc': 'eb953eda621048524cf29878e21129d9359d5e74cb1e8317745197171f52ff77',
    'base/power_monitor/power_monitor_device_source.cc': 'c59e67be5b6dfd967ee41761bd38375b1647b7e436f1e51061be90325b20aef4',
    'components/download/internal/common/BUILD.gn': '4becaa9c44905054ed922cd7879947468059df7f224a1328e84ea392fc7a2c11',
    'components/country_codes/country_codes.cc': 'ffab80913c3adee25e455f618b149f141abe710c44523a7d77e4aaf806a12bc6',
    'components/password_manager/core/browser/password_store/BUILD.gn': 'eff09d8fc85e9f079b38be5052883902ae349c0557890daaf76d7d320078eb19',
    'content/browser/browser_main_loop.cc': 'c6b3dda6bbd0337d1876c077b2b4490c2dd0889d6f8961105e0e58298f439b98',
    'content/browser/first_party_sets/first_party_sets_loader.cc': '60e43581c634669e22f3be52c37547531d7ea8bc1be5f10e328a1e65a89ee620',
    'content/browser/network_service_instance_impl.cc': '722db4f51c2b38fe66f2ce0fcbb81bff886731d81eecdbde2827f695fcb5bc75',
    'content/browser/network_service_instance_impl.h': '5847bbb4f521a1a15fd631d3a0f2ca21a8ce77c6059e3277adca9ebd6513d7f0',
    'mojo/public/cpp/platform/BUILD.gn': '4eaffabd539552966ebd0d4a1fc81eda7eff6a66ffba97155ab824f94bd0c924',
    'mojo/public/cpp/platform/platform_channel_server.cc': '56e3d1dfdbfa12e12fa4ae4eb35ab5e83bd5266c7723d53bd1c295a8bb88d7db',
    'content/browser/devtools/protocol/media_recorder.cc': 'bdd28b29ad339f8bcbdb0a9454416bc75178cfd719dae9eec3f9119b1ca76075',
    'content/browser/renderer_host/media/audio_output_authorization_handler.cc': '3173a242ae5cad78e422acbae3936623069b40657c3b957899f00416a673cdcc',
    'media/capture/video/mappable_shared_image_utils.cc': '943570000a103707b5bbd2a31451f99ccdd5a4e9041f3225136f2c252eee4753',
    'services/device/time_zone_monitor/time_zone_monitor.cc': 'd982fe5b64046b8fa754d9a2fd67885869fd139023fe7caaf858eb8f5b9554c9',
    'services/resource_coordinator/public/cpp/memory_instrumentation/os_metrics.cc': 'bba4951df19712f08c3f82de1e008b594959e007341d66fb4f7608814a302dd3',
    'ui/base/idle/BUILD.gn': '6915bffcd4ae82fac8aa963e43dbdb3119353bfbd919d33d6babe96bc2682d96',
    'gpu/config/BUILD.gn': 'a4e840f4ff5892fe61d35b8ba5639384bcbe0ccf92b957f329646dd380e36f5c',
    'gpu/config/gpu_control_list.cc': 'de694e9c529e4c8e908ff868c371776815ce4264a43aaf623a7933b643d79167',
    'gpu/config/gpu_control_list.h': '486d7214632bdbe8a2e5dfed5d1ab047e5c5b8bf39c32995f1cdfdbf9e304acb',
    'gpu/ipc/service/BUILD.gn': '9e8d85e5a96e7541da02cf1981b7138a529823931d7185708004be2205fe5fda',
    'v8/src/objects/js-duration-format.cc': '05e9f174a75d6475511caeae5380135ff559fe19fdc6dc94bff671f9f0cfbe96',
    'ui/gfx/BUILD.gn': '87ecfc028a6d4026903fa0cfc15a368c73eaf5040296020297ce83ccbe41c9b7',
    'ui/gfx/animation/animation.cc': '158dff731bd19a52e5a021dc7cb0fcb858f1b8fb6521a7aa76481ba58be575c2',
    'ui/shell_dialogs/BUILD.gn': 'f1e411d4111d04bc6afb691c319513f0e4ddf23ea46b2f8daf86c6a34fe1df09',
    'third_party/blink/renderer/platform/fonts/fuchsia/font_cache_fuchsia.cc': '57f070c5b98da2c865daf17f0f8ee33756f4b676f7d19fbc002540a8beadd2ef',
    'third_party/blink/renderer/core/layout/build.gni': 'b73f04ae975b6e40d9549710404e79d2e5b819a6b281de7dd8ea4d5269f6b621',
    'content/browser/scheduler/responsiveness/native_event_observer.cc': '2f278146f498837f6078cf65eedb4752ba76a1987d1e79222d19d0bb56f94a53',
    'content/browser/scheduler/responsiveness/native_event_observer.h': 'b2e8a2ba7dd85c65ebbdd557a211dd630b6a9ece3d8c1c8edf00f346447fa65a',
    'content/renderer/BUILD.gn': '1353e1e2307cac6f02a7b85d0fce41159c6cbbdd84223ded2f9ffba28c196987',
    'content/renderer/renderer_main.cc': '68f076ef228aad9d74643fb24181f3aa0433c4b9c49e6bffd490b07b4138c283',
    'content/shell/renderer/shell_render_frame_observer.cc': '2de42c455df1255576027f3dc1846fbdebfbc9ad0baaa12d0ee96fbae7120688',
    'content/shell/renderer/shell_content_renderer_client.cc': '1276b7e74d3be22a3167308bd61f9fab7a8bb9d6ae5e6fb4f8bf1c4ee05cebae',
    'third_party/libjpeg_turbo/BUILD.gn': 'e1d6fdfcfca57a2b6fc7138a7d1b1b1595e5206ac4acf2a6ff28f2e7bd2b948f',
    'skia/ext/font_utils.cc': '2b535e7bfcd11e3610c0850ab73c617568e469bc1b9b761c1b9363c549406f9f',
    'content/app/content_main_runner_impl.cc': '8e7073d64f9252ec1aaaabaf249c970eba6ff6e9e4eb80d7f0bb8b03c11ba0b2',
    'content/app/initialize_mojo_core.cc': '8d7c906e450eed90db97be472c5bf6de6992ab41bb88332e9b69c62933d3f5ff',
    'content/shell/common/shell_paths.cc': 'd19225ef1c8017cf96466945cf026d5b71da62ef3f78266631d019789a776383',
    'content/renderer/render_thread_impl.cc': '3b0904ac8fd3296b30f4fd84c8ca071ef952715c03426d92e16131b49606baa8',
    'third_party/openscreen/src/util/BUILD.gn': 'b9d5f24c1a30f8bee284f064f8240a331554d11318163e3a4aa1d76ebe6c791a',
    'third_party/openscreen/src/util/json/serde_json.rs': 'e1904815b6e9df8b67d3b800fb390493fe06020a1e418f05a7be9e9f694aaeca',
    'components/password_manager/core/browser/password_form_manager.cc': '1e9b39900874ef2731dd50ec5b44015a6759cdb6d02cfba4dec87d4643c77d52',
    'content/browser/direct_sockets/direct_sockets_service_impl.cc': '3fc27deb81f18466c9474cb2b05358cc70fcd241697ae689320ee1b881764e34',
    'content/child/child_thread_impl.cc': '023bf8bc78fd5b947e2e33af2683b36bff5df7434d8885d56afd385b64d4e2a8',
    'content/common/pseudonymization_salt.h': '59f096196d437ba14bc6f827e0591e753e107575a55a134c36d34a1ee617e294',
    'content/common/pseudonymization_salt.cc': 'f50a7e2dbbef2d48e3bcfb8a0377b2615f6b9295b618620bf7b406cb542cc74a',
    'mojo/public/cpp/platform/platform_channel.h': '08f515662a1e44908cddeee24c9b0722c679608c7a75190fc41d7ead3fc35a08',
    'content/common/BUILD.gn': '75118112f64ff9f3fbf7722bdae3e84c30488d7a86e165d4a318b3d97b6908c0',
    'services/cert_verifier/cert_verifier_creation.cc': '21f22f157b7bcf337553c77783fe50aedcded0ec8f5a25d4da205ec54a89a962',
    'services/cert_verifier/cert_verifier_service_factory.cc': '876893c412de6ea00bad098201fb1b94b19fc426cabb250eaeb7a858ccb9510c',
    'mojo/public/cpp/bindings/clone_traits.h': 'be74adae27302c13c1ae23f507bc1c92d89d501528ea3f4274251e5762d85060',
    'mojo/public/cpp/bindings/direct_receiver.cc': 'cc648e45406a9a13a829fb740aaa5e27dcfeb2f5f29e694e0886e47948632f4d',
    'content/browser/video_capture_service_impl.cc': 'fe26d1f908494795feef87e694af03247667e8fbf8ab6be174601f2239071d44',
    'content/browser/renderer_host/media/media_devices_dispatcher_host.h': '0cf8a73547b83e001e7fbee152ae90573b6aa00005f331b353c7acb4b74e077f',
    'content/browser/renderer_host/media/media_devices_dispatcher_host.cc': 'd413bc1069ee4862fd6838f1af605ed15762a637b9562f19e392db48773cbb57',
    'content/browser/renderer_host/media/media_stream_dispatcher_host.h': '9046fc9cecba8740a3f11d7ece5690b46abcf346444cb5757f378daf6b6c94e3',
    'content/browser/renderer_host/media/media_stream_dispatcher_host.cc': '52f8b7ecb4f38239188b7dddaa7cc0f88def33ed9a1df532de886b21d53a27d4',
    'content/browser/renderer_host/media/media_stream_manager.cc': 'b483600aed476ec6d39adf41816057ddf529aa25394fd5cf82074cb864ce6d01',
    'content/browser/renderer_host/render_process_host_impl.cc': 'cc3d207006c60ce1a91a91d831710cc173379755fddf4a1a01ce66c152e1ecc0',
    'content/browser/startup_helper.cc': 'bb9b25a5a4578f867e0c47e255309f57844f8a903d67cabb8c669455a7042d11',
    'base/threading/thread.cc': 'af408e7f452306db5184556eccc40a181eed6edc33d616bffef051e416af1cc1',
    'third_party/zstd/BUILD.gn': 'f6368bcfc407be3a784fb23dec587ca84276dd42a2bb1518b1e3a484dd5ebf71',
    'content/browser/download/save_package.cc': '18bb09b926997d73a7ee149f26927fcd0f7baa1a35113292dc25ba0c5ecf2d93',
    'content/browser/loader/file_url_loader_factory.cc': '69f33a329bf3c45f4aaa066f48dca3a2ea6594a539389ec82290978b0d494f7d',
    'content/browser/devtools/devtools_agent_host_impl.cc': '108ffb6c3660072d42ef10d1fa6a7d16edc623cbf083bde8d8f4a45c2e4602bc',
    'net/disk_cache/disk_cache.cc': 'f0e1447aaad356d5e9677e7ee8b1d89d109b7bc450cfb31460f991b1a862a0ed',
    'content/browser/security/cpsp/child_process_security_policy_impl.rs': '24028ee74dadb0a32154dada4a59d83458dd84f9a04fabc9e987545946399322',
    'content/browser/child_process_launcher_helper.h': '362d971600352b59705a30a05d5abfe02276d8d4469554ecbd312c88c4c3867f',
    'content/browser/child_process_launcher_helper.cc': 'd115b945a53dbf3e24ea5814a5530217bb5326014f847219622a3f9ff5359503',
    'content/browser/indexed_db/indexed_db_leveldb_coding.cc': '8301d98989bdd2a6589b6b1218720256d027d9270b7a0f458b3ea5440982526b',
    'url/url.rs': 'bccdb6a1881cc4709a6cb1bf175965f6a7599a468b9a86b74395f2787e11f947',
    'url/gurl.rs': 'f7af581ac470692e51989635ec946dcebd7d58c600694f046e246dee8c685961',
    'url/origin.rs': '68240485bfe8381a43583b47fdbaae621ff6ef40dfcc63a6aacd17f24cdbd8d0',
    'components/services/storage/indexed_db/scopes/varint_coding.cc': 'caf061d160b255c29b04fd2fe9fac75c487aa4554dd032656a2e5c401cbab8c1',
    'content/browser/browsing_instance_id.rs': '9c208a19c634aa006b6fb152cd9b6a38d9febdd56e93fdc53bcfe09b9f9aa932',
    'content/common/child_process_id.rs': '85ac5606dae48a977d701a8d6bf31f11e63e5980f3a89d65eff59835cf5d01d2',
    'storage/common/file_system/file_system_types.rs': '069dc8441496f5e30b65d92b930b23d68753ba242812a4483cc5feead0794ff1',
    'components/services/filesystem/util.cc': 'f4ee6abf67092ac202513e81304cb2032ce5b72d0cb2e2a8946f1ce2a488b04b',
    'content/browser/BUILD.gn': '8e50e4cf05ee4966357c6914a876e3f710a593c55dd777d57da69d311528a859',
    'content/browser/security/cpsp/lib.rs': '25c7ffb3fa6ee7f6a535c6d53c3b91818802469c01f563256c5d97e844301e5f',
    'base/unguessable_token.rs': '6dc88eb50bc751cb41e811b85744f2a6b22c977abd9779c7c221f2b77352f77a',
    'components/autofill/core/common/dense_set.h': '5a06e08bfd609cacb1a49720d1febb7131b60dfe619892d6c107aeeb9cea1a1f',
    'components/autofill/core/browser/form_structure_rationalizer.cc': 'f61a3d7e3aced163f6a58832d5580dc7c2199037e233dd9c21791fd676aebe69',
    'components/feature_engagement/public/feature_constants.h': '1ee7da5199e024e09af2ff79b92248367dc59cf4bbd727de88b12cc84e8918f5',
    'components/feature_engagement/public/feature_constants.cc': '52993a8af7f811323dbf60e74c3bb316ec05aca2680893311c5b6d1a38ad1f5a',
    'components/autofill/core/browser/geo/country_data.h': 'f5552f9de42dd9fbeaa8ecc8975cfcbbbdb900d6051031bcfee97c0aeb7e7373',
    'third_party/rust/subtle/v2/BUILD.gn': '448f38faf397e5e80f1c6d4ecc66b6b176343ca71b9d40e9c5500adb0e056f4a',
    'base/feature.rs': 'c3213c03ef957a5b207a0eb7626ec420b442ad44fdfc0a7b2f598b2f383dfa1f',
    'third_party/libaddressinput/src/cpp/src/language.cc': '34bc28e146cc1f84bfd2d123cc3762e4d252eb0a1d4f426e72dfc87e267bfa1d',
    'components/translate/core/browser/translate_language_list.cc': '192caec2c15b5324c9c02b9a61b504612b8d55e8cf00f3a6a02724f7bab1b5b0',
    'device/fido/large_blob.cc': '6c3695370114ccfb3757405d7ee47ec3ab25b24ec28429fd265963d9a978edf2',
    'content/shell/app/shell_main_delegate.cc': 'c22470ba2711a4c3c5a672da9d23519234aee785fb9d82a1ab03b97478a6b260',
    'content/shell/app/shell_main_delegate.h': '5948c20805ff067ebfcba616f2674de75234c07ef10286502de74e586b59fb61',
    'content/shell/utility/shell_content_utility_client.cc': '717a140d90467bcea90f1350d3f8e95a1f203b66b186901a58cfdac56a6d2e32',
    'content/shell/utility/shell_content_utility_client.h': 'e03b6eeafbfd25d7145e9a9e6d505f222979d38be5073782ef3db257d1e01254',
    'content/test/BUILD.gn': '0b88488b2711e92398cb75044339f6079c4303a25b302c00934ec97599b5a2be',
    'components/variations/BUILD.gn': '7d1396e4f3d76bf971768656bada3ec446d1240548e4feef759a388cfc9fdb8b',
    'ui/aura/BUILD.gn': '414922b2a08bd599710c68d1677ab768d12a2bdceda9ac3c8111306062540255',
    'ui/views/BUILD.gn': '0b43be000d19b5dbb598b11038fc5e7e3509beded45a8e7018ed4c71c2c191a9',
    'components/content_settings/core/browser/website_settings_registry.cc': '17715bfd3889557540b351cb26f4c152e28facd5bac2dda0bc3d7666ad25f09b',
    'components/content_settings/core/browser/website_settings_registry.h': '89de2faf75dc475d10c56057ed2e60602407464f194e3e0eb5477249014e67f4',
    'third_party/abseil-cpp/absl/flags/parse.cc': '7a14edc39d268763e4d817ed112deac88d4ad99e9141d3833e32a58fbf9a6d14',
    'third_party/abseil-cpp/absl/flags/BUILD.gn': '743a9fa7a460b1c95aa0bbf5cc3c011c6fabd5df622f9855d39f76df941c280e',
    'components/sync_device_info/local_device_info_util.cc': 'f94d5ee21002bcdd3a1ec77f73c8a52f4eae95760f3cf56ff2d0065cbf9b1fa3',
    'components/webui/flags/flags_state.h': '63668ddb8349048e6e49cf59aa83111777eb395f321cc9235b459358604e38df',
    'components/webui/flags/flags_state.cc': '64aa06d9e6dfc9fa6b66460b47339f59e0382cab0273d4f236692fe9e8f284b6',
    'services/data_decoder/xml/BUILD.gn': '10127a1dca3537dedbfeac9a6ef65cb94fbf8bb2d5e85262eaf0378467216f19',
    'services/data_decoder/xml/lib.rs': '2be0ffb6e74c7de7f103a1fba92bc19abda2a6b294e05363ab008a93f58558b0',
    'components/variations/service/variations_service.cc': 'ce6bd6fc780294154f330a721c1f15a7159423ca6cd4949e67f75a61d0d034ac',
    'components/update_client/update_query_params.cc': '58ff124c2ff76af8b412c599bb79ec22db02af3a80acda69e1fb271fc4f2b896',
    'components/web_package/signed_web_bundles/signed_web_bundle_id.cc': '861151c5449c65e887c8a7f538453a030da67cd3385184b89aad14e0587376fc',
    'components/webrtc/thread_wrapper.cc': '29e492e293ee4f655e2f368e00e8e85ababf974f32352adbe803201311dde756',
    'third_party/blink/renderer/modules/peerconnection/rtc_peer_connection_ice_error_event.cc': '87e36b9d3f2f1df791028a4144d4c39c483901f0927564ac2e40a34a61e128bb',
    'components/policy/tools/generate_policy_source_test_data.py': '2cd9856badf515dfebf09ee7de63c40e276d0cc12f91629c763845a015dbc4a1',
    'components/policy/core/common/policy_proto_decoders.cc': '719c45aabbcfb5bf596a758cae64c8ec34463d1a0646d27dea0925c9ef019cd3',
    'components/trusted_vault/trusted_vault_connection_impl.cc': '4883af6c471743d3cf108f1c3d006f6c071c24636061ac75bd6559ccfcecda76',
    'mojo/core/ipcz_driver/driver.cc': '1ebff7d08ecace30299584918b833d6a853c7fb197b81ba1a622e7d145edf655',
    'base/test/BUILD.gn': '56ca0337fff3fd1bfb8c9920e2474b145b0fbbe8bfc6c8422615c3e6607fe5fa',
    'mojo/core/BUILD.gn': '9a7918fe485cbb69ae3f0541b6a56eb71e320a3a36544fdda339dee7ca6a3c9a',
    'mojo/core/channel.cc': 'a0e103a7b48fc717d6277567ffaf0492df0881d476ff049ed6a7a52c597781f0',
    'mojo/core/ipcz_driver/transport.cc': '2005a844e71e677458ff7adf847f7f75d7a090bf9f39e6cb41211b65db15c262',
    'net/dns/BUILD.gn': '2692ef08a08bbe21320f26b4089603aeb1aebe5fd3dcb7612fee8b73a5b30755',
    'ui/gl/BUILD.gn': 'a784d51205f7e6b4b58be36af9d54e4aeeef395b452fe34372b5c2af19a3c28c',
    'ui/gl/features.gni': 'ff407f0a766edbd90d275a00c823b91da608485d6d1f4ced58f6f45e712b362c',
    'third_party/blink/renderer/modules/mediastream/web_media_player_ms_compositor.cc': '949e3dfd732a6ff8393a1b8de623034d2347824388c422b398a3e7c752d6dbb6',
    'third_party/blink/renderer/core/layout/layout_shift_tracker.cc': 'eb4ebd43f1ee795131596d5db8927f93b068b9dc8a9a565abc35900969e1ab38',
    'base/version_info/version_info.h': 'e4e286ddc4b778a11161381eb60be02ba6bb049566d7023852a6620816010959',
    'components/signin/internal/identity_manager/profile_oauth2_token_service_builder.cc': '2a4eddfa209120fd21a95583fa642f5d361911196fa9c9568805a6ef65cbba3c',
    'components/policy/core/common/cloud/cloud_policy_util.cc': '792e95152fa99df555138805883521a71f948b45248f18e1ca1372661f193913',
    'components/policy/tools/generate_policy_source_test.py': '5742525afea88d2238ada162b6e901bc0bdd32afe21d1c3e0508353293fb2cb2',
    'third_party/blink/renderer/core/frame/performance_monitor.cc': '92153300e9a32c8fd75305671d5236775e6f0fc6acdc13ea51d2d8ec6e56e8ca',
    'third_party/blink/renderer/core/css/font_size_functions.cc': 'edb62eaf6521d50b017de1575b400f54871a4c3a7cafdd837aa2743c7eafe494',
    'third_party/blink/renderer/core/dom/layout_tree_builder_traversal.cc': '6b5b92b781684d6b307f3144b7b2a28650bff26e14c7878db5610c90a104aed5',
    'third_party/blink/renderer/core/dom/node.cc': '1bd5779c5c64a6a73797610e6e4e76162272f759c0ef5a45c5e652d61cb52f5b',
    'third_party/blink/renderer/core/xml/parser/xml_ffi.rs': '9492a6ae1838f2ee99ac882b0e8daac5f662b1d06c7ad391b8a92f70374c38c1',
    'third_party/blink/renderer/core/BUILD.gn': '5759bc29587d365cd29730da721952f81314daba2b7a11810c5912c9daa37041',
    'base/files/file_enumerator.h': '19ab1de1387f34f0ff1b3969ef0a43f5f22d3bbc9dbfb363188fcbef2174a1e9',
    'base/files/file_enumerator_posix.cc': 'bdfaafde8ca67ceab788ae43f87104c2454046446748857c2169f5d831240615',
    'third_party/abseil-cpp/absl/time/internal/cctz/src/time_zone_format.cc': 'deec1045dec9fe5a4ac9d404459080039cdaa34769a9331fcbc0dbb1b604ddc0',
    'third_party/perfetto/src/tracing/BUILD.gn': 'd4469453da5cce17e6368fc3ceb0c6e664c46be27a600d87f1a562a16ae15d80',
    'storage/common/file_system/file_system_util.cc': '4f75282a4143fbf50483d2edb30173745188efe0ad00e95384e0dae7142b6a7d',
    'base/profiler/stack_sampler_posix.cc': 'd6394f26281ed8cc2fe05d035d2d238fda62739a4f0056f374f01a9a4cf2f5e1',
    'base/profiler/module_cache.cc': '3eafd695681416a3fce5f34ea3fb399042041fdcfcbda8e5f3d0fd0696fd7132',
    'base/time/time_exploded_posix.cc': '71b40743ad0c11933e5b6460c6119b44c8347ae477864c6a336a1fcc0a189d99',
    'content/browser/devtools/devtools_http_handler.cc': 'c9b306d5c2aeac078d50c6ebbfb44727c301ae11e5309a87da6a596f7d105680',
    'base/synchronization/condition_variable.h': '782208ef78207479f09d8f4562ca20b863a17075aa09d48d4769b29dc624282d',
    'third_party/blink/renderer/core/execution_context/navigator_base.cc': '64b29bb294db26511bd68cb304837bca69fd13b16daf318eae6efbe0565d944b',
    'third_party/blink/renderer/core/frame/navigator_id.cc': '54f7a3074ed8bcb783b6870c27423438d4ae9f9f1e53132a29754b7bfc6130ac',
    'components/embedder_support/user_agent_utils.cc': '0e3acc91465a072ec95505443a641ae60666d84beabe35107ccd3e084313a094',
    'content/shell/browser/shell_content_browser_client.cc': '2aadd02a544344e32895593d1dce9cf3fd053b17b3b0952aff921ae7c670b796',
    'third_party/rust/chromium_crates_io/vendor/xml-v1/src/lib.rs': '9f68b90c472b7bc35c74d8b22425669b434f12bdd86bf39442cf8b2624907b9d',
    'third_party/rust/xml/v1/BUILD.gn': '3e8bac014fec61ff8d85bdaaa37bd5d20ca5521b0871374160ebeb4edde8dae2',
    'third_party/blink/renderer/platform/heap/thread_state.cc': '42bcd0b4dac5782fd87ee118d3f456473ae030908abb64bb04a64648e5f71df6',
    'third_party/blink/renderer/platform/heap/BUILD.gn': '1fb96262b39ebdbda7b74f8a30c0376766728ea3838c497d80b3be42502504d1',
    'third_party/blink/renderer/platform/scheduler/common/thread.cc': '78af9280c556848325eac7cf12a8c6da965db5175d912514bd4c091610bce600',
    'base/synchronization/waitable_event_posix.cc': '7f233208fed348aa2b87a6ce1758498b7e579b2d2118cd48502bc93f8f949524',
    'base/synchronization/waitable_event_watcher_posix.cc': '4ff72ab1af4b22b14b2d0579f7b1815461cabaacab06ea39824c25da64386139',
    'third_party/blink/renderer/platform/p2p/ipc_network_manager.cc': '11f7271c30b1e7902c2f5f9ec15daf3812dc860b5baeadd5008a0bb89f534063',
    'third_party/blink/renderer/platform/fonts/font_platform_data.cc': '0da9887c8721ddb66fdc64abe91633e2f14247a9de0a49ea02ad72064abfcb8e',
    'third_party/blink/renderer/platform/geometry/contoured_rect.h': '7bde7e31d79df704ff620b2d9b7bcb2c50b01a716f3c48baf4dd83bc51df3fdf',
    'third_party/rust/jxl/v0_7/wrapper/lib.rs': '84f1906b126e73670d10ac886fe06bcc4aaa9e4b5bdc83e4194c984b46a11d6d',
    'third_party/blink/renderer/platform/fonts/ift/ift_patcher.rs': 'f4751780c29c81f5ef137cb4839d0884953992a1ebc01ddcf28b473de918d547',
    'third_party/rust/jxl/v0_7/wrapper/BUILD.gn': 'e2bf9f6b40031b2bb9df059ebed383f4750449631304adb558c503dd96bd798e',
    'gpu/ipc/service/gpu_init.cc': '477333c1d1d3b0f9027d958d8ba5d92a9be13ed24d716cef6953acdc848d5875',
    'media/webrtc/helpers.cc': 'd11563f636d44be6f3e477d87ca2499250fc58451f8832c36c8ac1f3df5dde2f',
    'third_party/tflite_support/src/tensorflow_lite_support/cc/utils/common_utils.cc': 'ba96c3d968c0cf7c0deec4367fbe99b39221d2d7f7cc2fc9d85c173da62919a3',
    'third_party/tflite_support/src/tensorflow_lite_support/cc/task/core/task_utils.cc': 'ddb387c15b1b8800b3410b155428e9ae0c206893111375da590b21053eb54db4',
    'third_party/tflite_support/src/tensorflow_lite_support/cc/task/core/external_file_handler.h': '6d27a1918e4e5352c2a58b79e3b562d92313ce57d21cf301045f038df55e3ed5',
    'third_party/tflite_support/src/tensorflow_lite_support/cc/task/core/external_file_handler.cc': '75ef020892c2546d270c6256e6ed3aee0187d481147d3003ed7b7411ba015d1d',
    'third_party/tflite_support/BUILD.gn': '28d2c16ec25adf6e333b3226e1c1409bf6b9d99230a1f0787d99466efd8af2e1',
    'gpu/command_buffer/service/shared_image/shared_image_factory.cc': '9f54847958dc5bc11a65d0c2c75fc83bd27a5f9d9a3d9124679f956ea3a07bc6',
    'gpu/command_buffer/service/shared_image/ozone_image_backing.cc': '3449592a0a83f50deb5e1fd67b76e40f70c75dde17f6eaa718a85c1c1e312cca',
    'v8/src/maglev/maglev-graph-serializer.h': '0fd666b274048a275a238a507b4527ef603081d523a5d010d6af2694ce7a1a23',
    'v8/src/maglev/maglev-graph-serializer.cc': 'cd48267c83d41c90b0b2e210051f95745208d53c06f36b1f91969b8822492387',
    'v8/src/maglev/maglev-graph-printer.cc': '52053c63f1fb1952a02722650e08003b8fa7a0a29bf15f7ee4642939815e9c42',
    'v8/src/regexp/regexp-compiler.h': '6b29acf7cf0c52ce53bba61705f9b48d774e4a0e52090b4c608ab0b1ee33a6e0',
    'v8/src/snapshot/sort-builtins.cc': '254b4cd602f3bbe5e6b3ec992199af59f8f88aa8131a0a142b395b61ccc61578',
    'v8/src/libsampler/sampler.h': 'c9da2e480aee8f7e9ec7f02db6a1d342f6115e6e786554989ea22391c9a7ba96',
    'v8/src/libsampler/sampler.cc': '820b7369a57081f84785d4bcaa13b7e9d796ed0c556ef1557b8fe1d7ba506535',
    'v8/include/v8-profiler.h': '45fea61546186a64d2880ec67d779314471b7009a31f4371d2e6848164323c8e',
    'v8/src/profiler/cpu-profiler.cc': '55b6d006a1286003df0f03f057824c3dadd02683e07d5bd4c8220ffcd57e75cf',
    'v8/src/profiler/tracing-cpu-profiler.cc': '017f30016edab2401a3ec0e0898542cab3e7b18734ede84adfe63cd9b0d0589b',
    'v8/src/logging/log.cc': '48bc10532221f2301a37a8015db44dbd7636ebc3a68701ef38e7843f3845fde4',
    'v8/src/inspector/v8-profiler-agent-impl.cc': '4db6678ad50265752e74d1c918a3a4c751209e13f58b86b7771b314d032bb315',
    'third_party/blink/renderer/core/timing/profiler_group.cc': 'c17cfbdd64af7a59850a9bfa3657ccd4cf682f40d5054846d2edc63fe85016a6',
    'v8/src/utils/output-stream.h': 'dbaab33673ad42f09534547e496b7f7bb61deafdc1259342a4608faf083f81f0',
    'v8/src/init/v8.cc': '0338198c1e3ea35cb04970e9a23fc2d297f13c3d2a60d70a213ba0d588638a39',
    'v8/src/execution/isolate.cc': 'ba3f4babb60cb76c6a5da1c6de04f6c172a41e39fcc3b3603ba527773a822110',
    'v8/src/builtins/builtins-effects-analyzer.cc': 'e834889b9e866db4c95eb1c40d5b72292238a00a306988fb283de50bfbde5edb',
    'ui/base/metadata/base_type_conversion.cc': 'be18aa05a14c9212e6e4887ec218bf325ac6d459787993ea7dd5a9c617fb79ae',
    'base/allocator/partition_allocator/src/partition_alloc/page_allocator.h': '2ef57bd01707f69865a055297e6d9ef3c7f1d111d2867c9d04fcfddaf077ec99',
    'gin/v8_platform_page_allocator.cc': '01f41de8d876c72ce05da4c3e12e5b7eabeee9f289f35b2d242ee0cf57aa5358',
    'v8/src/compiler/turbofan-graph-visualizer.h': '2ea062db4022469e9fac4450f91715642337f9487b459104e2794fe6f1ded701',
    'v8/src/compiler/turbofan-graph-visualizer.cc': '3a6be8c85fbc2e2c222f9e7089b6f61c64ac68c6c9c654d356afe69e91bcf85b',
    'v8/src/compiler/pipeline.cc': '3442067d9f4831f8eba4b220df39318dbeb24bdabd1dfc6201fa494547d18d03',
    'v8/src/compiler/turboshaft/graph-visualizer.cc': 'c4e6302783c1e32d5749f031dc8a341f51a7271feadab04b4d134597023ae1a5',
    'v8/src/compiler/turboshaft/graph-visualizer.h': 'f29d85496078b2ae982c99dbd5cd68d9253cf26bbc05399587aad12c666208f9',
    'v8/src/compiler/turboshaft/phase.cc': '6a08581f1cbacfdfb3fadb7dcda94571e6279b59e77f7b8cebac59f75cd7442c',
    'v8/src/compiler/turboshaft/phase.h': '2a43f994edbefaa5057b4a4dccaf3350e6edaea18dda5841f6449ed78a93e3ee',
    'third_party/blink/renderer/platform/wtf/stack_util.cc': '9daf8af7c2c1b81564f0feddfeed99680ef6e7f3d07ee14963937337b8eee847',
    'third_party/blink/renderer/platform/wtf/text/text_codec_cjk.cc': 'ecb16867aedc6632ff57dc6bedc29863eec16bd0540d0e0790c85df7a1018a2e',
    'media/capture/video/fake_video_capture_device_factory.cc': '36bfad0f39d35ac30f8c0824313ef2c6cb1922e9974acfcb1749ccf58e44929b',
    'third_party/blink/common/chrome_debug_urls.cc': 'c5ba3eae05615c46ba99bf93deee57550a5b6beeaf4d6cd9b9484199fc8503bf',
    'components/url_pattern_index/fuzzy_pattern_matching.cc': 'b5f70c07dc93c520c237d3139319031293752b90bf569acaedaf03338686f836',
    'components/url_pattern_index/string_splitter.h': 'e0ddd80d13db82d600b090250d819ac1b70e7c6bdb5028fb5223639f92b1d27f',
    'components/url_pattern_index/ngram_extractor.h': '8b58710d0387ce0fa19a8928024405bd6d7485bcb0db92ebac8f281ebd04c80d',
    'components/persistent_cache/persistent_cache_collection.cc': 'c99c9a74273a154b83fd593c118146202fc192c884770c67e6291e161892db40',
    'third_party/rust/chromium_crates_io/vendor/jxl-v0_7/src/lib.rs': '05bd3165b0041f99618b8db0ebfe82b54225e837f708e77e5b6783422b0b5ac3',
    'third_party/rust/chromium_crates_io/vendor/incremental-font-transfer-v0_7/src/lib.rs': 'd7c57cdafb2b7f4fbefbba12914225db188eb89469fe626ae90d557aec131abb',
    'media/filters/symphonia_decoder_bridge.rs': '5509e4d0f5702c7e25e4a31c72e61c9878dd87282140031e144a6c443026552a',
    'third_party/rust/jxl/v0_7/BUILD.gn': '878fa1f1b9c1bdc89b6eede1aef65d83a6f4892c7ef0dfeaf5c298de3b4c9dbe',
    'third_party/rust/incremental_font_transfer/v0_7/BUILD.gn': '8f87c166f55cb70b77c96c0fb692cfde332c6dfd050f4542a082f045af23df41',
    'media/filters/BUILD.gn': '553c20d3bcf6d26f26a99ea715c2b27fd03d38f17ef4b533a7865a8aaaf4d745',
    'third_party/libzip/BUILD.gn': 'ed5976841b7f05bebe8f18e8497ca887c05394115a308844f2bb88a53bf06bfc',
    'third_party/libzip/src/lib/zip_random_unix.c': 'bdfb21c46c74ed01c4c90c7fa71299d2064e075020900ac3f7773135162295cc',
    'third_party/libzip/src/lib/zip_source_file_stdio_named.c': 'dfca47299bd6c810a5f3c1e485bba1faa7139258e31becc78752f8d4202b4efb',
    'third_party/rust/chromium_crates_io/vendor/symphonia-bundle-flac-v0_6/src/lib.rs': '5c03035d010d8181649e03aed09ce64d773f67a37a09d14ac31fba192431677d',
    'third_party/rust/chromium_crates_io/vendor/symphonia-codec-vorbis-v0_6/src/lib.rs': 'dc3da3d2add9258eeb15c4de51b94cdcad4638306cefce5f8a7b5c3917fea63c',
    'third_party/rust/chromium_crates_io/vendor/jxl_transforms-v0_7/src/lib.rs': 'fe3a84277a5e0b186a294baedc1b61511d244013c9023e5a6965aadad41c4d0f',
    'third_party/rust/chromium_crates_io/vendor/skera-v0_6/src/lib.rs': '21f71e83bb32860518b490df2d4fbfc4caf18d385c8dc2bc2dbee7733fe7406b',
    'third_party/blink/renderer/platform/audio/rustfft_ffi.rs': '52a5317f5074fcfa50dedb7aac8b88cdfd007c75e01f4438a27e144cd613400d',
    'third_party/rust/symphonia_bundle_flac/v0_6/BUILD.gn': 'b6d510e21c91c20edffac67d3df70dc7954bc89e7c54aace3967504a46edec58',
    'third_party/rust/symphonia_codec_vorbis/v0_6/BUILD.gn': 'cf36c83ce1b18e1ba53f6f8d851157a783345c35052ca23f498f6090d011dc3a',
    'third_party/rust/jxl_transforms/v0_7/BUILD.gn': '33a36be7643f5dfb27b510fee55a5eb1631b821a147ea4eb5edd22d2f2da47a3',
    'third_party/rust/skera/v0_6/BUILD.gn': '66e16feb1c01c4d879224df3d9ab0d9cbc90fb7cfe1ca7f02439d250c612922c',
    'third_party/rust/chromium_crates_io/vendor/libc-v0_2/src/lib.rs': '0701ce9606a01448c3229517fab308d49d160cccfca02ed6ebd8edfd8bb37d66',
    'third_party/libxslt/BUILD.gn': 'b110b5f7f8adf4ba550556bd99cd9d5ada2d39d72d29dba8c87c0f64fcb92b06',
    'third_party/rust/chromium_crates_io/vendor/symphonia-common-v0_6/src/lib.rs': '9837de3ab60d6ba8fc9540085b44ff424724aaca767446787ef634600ae2d2a7',
    'third_party/rust/chromium_crates_io/vendor/write-fonts-v0_52/src/lib.rs': '631ce3fa881c19575b2934cdc3906d538f6b844d4257df082dabee33b4764992',
    'third_party/rust/chromium_crates_io/vendor/jxl_simd-v0_7/src/lib.rs': '1073582d5400b057ac092a728da400587f0fc0c1b15eb0d6caf1119cbf460e1c',
    'third_party/rust/chromium_crates_io/vendor/shared-brotli-patch-decoder-v0_1/src/lib.rs': 'c89340c935c0e43df803fdb638c0a7872df662fbcb36c32ee20dc1c58121e4b3',
    'third_party/rust/chromium_crates_io/vendor/byteorder-v1/src/lib.rs': 'ab3394c385b32457795931440cfb8dbca70ba5d9e1a428fcf651f7ccb2d6c34f',
    'third_party/rust/chromium_crates_io/vendor/thiserror-v2/src/lib.rs': 'e9500c55d79b4fa491c6af99169ac3149c9592163b1997b0efd0385f5b930c3f',
    'third_party/blink/common/rust_crash/src/lib.rs': '3dd937934201f3165daff7c997b82977cc983a9be8b0efdfbfeeedb6337ce737',
    'components/base32/base32.rs': '72270bbfb2422d62255fc86a1eac962c51a2b045aa635516ba76231909b9485a',
    'device/base/string_util.rs': '4cbe3f729364ee31a11cfc56b5aa943880c19bb825c7cfcb2073f02137b8ff62',
    'third_party/blink/renderer/platform/fonts/opentype/format_check.rs': '7ccfeaf3ac51e4851e9266e68d14d0b95ab78b704bad29408a7e2f4ac4685299',
    'third_party/crabbyavif/src/sys/dav1d-sys/src/lib.rs': '0c474f2142ab077a8b71f03ae700168547770f016d4c84f33e27cd1ae64ec7bf',
    'third_party/crabbyavif/src/sys/libyuv-sys/src/lib.rs': 'acc99a25c9d8bb09b8360f9203c819e55356326846c651981743a9a30f863679',
    'third_party/crabbyavif/src/src/lib.rs': '618e61a83c455e36b6c511022e1e581e6ca6665eb392886a18f135cebc6d31de',
    'third_party/rust/symphonia_common/v0_6/BUILD.gn': '5fb2a53baccc958e8d159a5d9fceb68df1e093b963e3a1ebf1834db23269387a',
    'third_party/rust/write_fonts/v0_52/BUILD.gn': 'ff26ed2a64106de932d2d2393fcf1a765b8911ce28acc94304949782d72c7bb8',
    'third_party/rust/jxl_simd/v0_7/BUILD.gn': '92df2295129bea8847783ba3ea80ab46bd4dc91b46bd7ccf2ce75c3d62d5fc4c',
    'third_party/rust/shared_brotli_patch_decoder/v0_1/BUILD.gn': '951e5dae8d2db2d0314bbed5e248fc5fb09e3343637f8656f1fec8ea0b3f6053',
    'third_party/rust/byteorder/v1/BUILD.gn': '6ced7f187e60098a986095a4d8aea12b3989fc524ecc461464538dc9f8c3f64a',
    'third_party/rust/thiserror/v2/BUILD.gn': '2c03e7cacfe63c3ce20049b3dcea780a4ae9c95fc69b4504cd2f77722c733e80',
    'third_party/blink/common/rust_crash/BUILD.gn': 'e4df3572e9a0f8fcd0d869b56e1514255e7ae775fdcc1caf78c5a92c9b3ff4f8',
    'components/base32/BUILD.gn': '93cd1c37b27045bcd7a059c4d36254462e9588e2591e2315e3744e1a30f9fa21',
    'device/base/BUILD.gn': '9b95d9d830db2bbc7d1102ad1ada8972e52416ae3708640e5bec73a58370f0ee',
    'third_party/blink/renderer/platform/fonts/BUILD.gn': '0f2f96d43732dbbdcf6af65cff68c1bb8e2e4efa5b84a21ff8cddd99475e362d',
    'third_party/crabbyavif/BUILD.gn': '433a30e81b21678b416b760a2fd85e9b764930fa8a3bdf0aa8bcce76231e513c',
    'third_party/libzip/src/lib/zip_source_file_stdio.c': 'dfd727bbc85d5fe3c760545bb5c191908d7def1e4b635d7e87f580828dee7da9',
    'media/base/video_frame_layout.cc': 'e6f171df92c0f5260ebe23fb13ec810fd51a12d6965841514809d6ffb3753a2f',
    'media/capabilities/bucket_utility.cc': 'cfe93348cbbbdcbfccbbe8eb11d87a2c62164bcf25e62248d25fe32b984f6c0a',
    'third_party/rust/chromium_crates_io/vendor/symphonia-codec-pcm-v0_6/src/lib.rs': '1839e1ec9d37a3b89a76b8231ff6feccb49ae6fba6929b3d0f754da5f215df39',
    'third_party/rust/chromium_crates_io/vendor/symphonia-bundle-mp3-v0_6/src/lib.rs': 'e13d7932a2c97b9c0c02a42ca1adb90e1131b3bf9e118988219def771c94219f',
    'third_party/rust/symphonia_codec_pcm/v0_6/BUILD.gn': 'd7410f553690d61a7f0aa90aff7a2b0fce71938986b61f16777c0c086aca7800',
    'third_party/rust/symphonia_bundle_mp3/v0_6/BUILD.gn': '67b6130e3b4e97dc51770b1772725039cd94ae10d24034358b46e5577593099b',
    'components/url_formatter/url_fixer.cc': 'b8cfab9072f47f9eb2db4808a7b3378b96246cde6b8ede6aab1e03f6e142082c',
    'third_party/rust/chromium_crates_io/vendor/symphonia-metadata-v0_6/src/lib.rs': 'f12f0d0972603409913215917117515654b3970d5420955d80001e4a70ee2a91',
    'third_party/rust/symphonia_metadata/v0_6/BUILD.gn': 'ab78d4bb6971c43a60a37e3e4e1b363eeeea237d8f7bbbe3a1182ae62c59180d',
    'gpu/config/gpu_test_config.h': 'b54f2751170e429a42e1d7e00307df25b323184f0fd608dd298d1a014d9a71e9',
    'gpu/config/gpu_test_config.cc': '4273cd88ca3c2808b7a0740a1cf1da61f283699c3b7bff106633ad116be6176f',
    'ui/base/clipboard/clipboard_constants.h': 'b6b85707b619ca95b3e439083ecc4ee011d0d0e291f82ec020e91e530d0bd8db',
    'services/network/public/cpp/socket_broker_impl.cc': '0e501026cc2677a2105d68d6d74976da09059a3f46697192a510ada401899272',
    'components/autofill/core/common/signatures.cc': 'dc18ff0d8650ccf22c00a8c6e76c83fd464244465103a2c7a3786d1c455f9949',
    'third_party/abseil-cpp/absl/base/internal/raw_logging.cc': 'fced9c4d26a623f867f8518576a31666221d869036576bdfd577894cafebfde9',
    'third_party/abseil-cpp/absl/log/internal/log_message.cc': '4775adc6ed08fe96973ad5df71c51e900afad18fc19b0567728fba2d82b6410a',
    'third_party/libc++/src/src/support/runtime/exception_libcxxabi.ipp': '4af2f8818ec6e5c38c167f76ec711e6a2f0dcab9c98e6980fc3a6139bd2a4a54',
    'third_party/abseil-cpp/absl/synchronization/internal/futex.h': '15ee5c469729872e037599244cbe9fbd980408bb78776bc17ea57e3785edf6d2',
    'third_party/abseil-cpp/absl/base/internal/low_level_alloc.h': '0f7dd074b79f49b57c2491987e722dbc0301018937e2a0573e10b3df8afe0649',
    'third_party/abseil-cpp/absl/base/internal/low_level_alloc.cc': 'c8d0eb92b93100e440fc2f0c764c0161cc47024948762899fccc9dc0d38f7b69',
    'media/audio/BUILD.gn': '55ee2f0087bb287f3037f20f808d1f02ee229208b9b1cba18650e15b2f49065a',
    'third_party/rust/chromium_crates_io/vendor/symphonia-core-v0_6/src/lib.rs': 'c05fd0843120451d26b4ec70be2d92e0df90c70a07871f6296b284f78325f53c',
    'media/formats/mpeg/lib.rs': 'b4d9e7c3ca683348b53d663687834880cf1024c402c279658be010c926328c45',
    'media/parsers/parse_jpeg.rs': 'dc952fea4e2755d782dd2728cc08f53e11d716be874c5ef6a8ef0dabf336dc37',
    'third_party/rust/symphonia_core/v0_6/BUILD.gn': 'a4cd2daa8932ef86f3b56aa8600ea6647e977a4a1a489a323a7e823ddb477952',
    'media/formats/BUILD.gn': '59e4d55ff96ae6039e71e8ab61353282baa58ce6535528816d5684dfc944ac78',
    'media/parsers/BUILD.gn': 'bfccab3d9cdc99e4303f2ca747247f185113c9762efb161f0987e00e0f9de4a3',
    'build/rust/gni_impl/cpp_api_from_rust.gni': '2e2707c33968c4af5741978ace64bd304a74c0d30a48a0359d3446adb3e63714',
    'third_party/flac/include/share/compat.h': 'a004f501349d8f7612dbe45d6e4af1992f447db2fe9a16bb4ed22ae563c767e6',
    'third_party/flac/src/libFLAC/metadata_iterators.c': '8dcfb62d22351742f9b340067f323f42a52741e41407ce0ae1e505b903cdc001',
    'third_party/libwebm/source/mkvmuxer/mkvmuxerutil.cc': '1a3028c7a332eb00e220b033630e62b6c7b295dd46a7f441ee64e0fb932e65d8',
    'third_party/rust/chromium_crates_io/vendor/rustfft-v6/src/lib.rs': '615bfdec27855e78548a42cabfac5b0f573e891c5a80c9db493ca5dc2955a671',
    'third_party/rust-toolchain/lib/third_party/crubit/support/crubit_bridge_rust/src/bridge.rs': 'e3ae4b6d991b8fd0d9aeed2a31b54703cc730bd9061555cae5f4536c56d0afef',
    'third_party/rust-toolchain/lib/third_party/crubit/support/rs_std/lossy_formatter_for_bindings.rs': 'aa4e8cf9cbabff4ec98df2a23d587c7099a824d834f0997bffa281d49ee3346d',
    'third_party/rust/rustfft/v6/BUILD.gn': '130464aff608f94b86cf02e5db3c7a6a8791e03f5400c98f454cf71eb91812a6',
    'third_party/iamf_tools/src/iamf/common/read_bit_buffer.h': 'efe6e090b2645150797908e7d05f9b8923263facd6fbce290f10eb84e460799b',
    'third_party/iamf_tools/src/iamf/common/read_bit_buffer.cc': '1fa256493a2295ecc19a311baac65f33587623f910c99190eaffcc4f43f15fd4',
    'third_party/iamf_tools/src/iamf/common/write_bit_buffer.h': '5900055accfb48bfb3dfe6d44465f8135112d023b59a01c2c579f0906a89b7f5',
    'third_party/iamf_tools/src/iamf/common/write_bit_buffer.cc': 'eb43e5827d0f05820764b530d32ad32cddfeb8bd2689691a287bb5360f99377f',
    'third_party/federated_compute/src/fcp/base/platform.cc': '38c4c5065f8ccd732746bbd0b59d371c4fc988de237defbd465879eb4f830aaa',
    'third_party/federated_compute/BUILD.gn': '10f6597f3b3b8d35900bb62f93b39f317f5758169a904182618b10476e5079ad',
    'third_party/libc++/src/src/future.cpp': 'd80ad8b23273a0966244ab6f6ac311287f02607b1d6932825ed8398974380be2',
    'third_party/llvm-libc/src/src/locale/setlocale.cpp': '59bf8d962804098433065b0392eb8465aef63b0be8fa3e4b5487e90ec4a93698',
    'third_party/sqlite/BUILD.gn': 'e1a9aee1339606b6c449048d0e95fbca3d1ba78013a5069a74761fc213e62239',
    'third_party/sqlite/src/amalgamation/sqlite3.c': 'ea161c3d769c912daae4333711b6ab2f8696c1a68f6bb2b26ef37c07df699f66',
    'sql/vfs_wrapper.cc': 'd71dcccbd31583c5be9f935b1e6bd0c2fe1938919cf1dbd162ad520929b21fee',
    'sql/database.cc': 'db203da3ce869d05b737fa1503e48579bb3a98d7ec439292b56e2618fa1f3872',
    'build/rust/crubit/BUILD.gn': 'c9d2a19973860b3562144ad1056ec9e124445b458ecd37f63c870dc0380fd748',
    'third_party/rust-toolchain/lib/third_party/crubit/support/forward_declare.rs': 'b711e197208a90ac74472024dafe3b6fc9a8d4b4854f839db23ac8ab38fe5e21',
    'third_party/rust-toolchain/lib/third_party/crubit/support/oops.rs': '4c3c21b5dfe0e7519b6a054a0c2b55532740f14f09a09b5a5b3e729933a77c21',
    'third_party/rust-toolchain/lib/third_party/crubit/support/operator.rs': '897a90a4b27f2ca4773672507cb5b4aee34683b8e056d4c8aabf676eeb3db922',
    'third_party/rust-toolchain/lib/third_party/crubit/support/rs_std/lossy_formatter.rs': '3c5c2e594d512ddf39f6af424fe4d05ae05e0fea4aeb393229416e6232e9c71b',
    'third_party/angle/src/libANGLE/Framebuffer.cpp': 'db4eee6a3982f159bc7f0bebef2a4ee1db2b9c99ac725c3ededc39db1a83c405',
    'third_party/angle/src/libANGLE/PixelLocalStorage.cpp': '0033b0b95c886c26acb3473a7cee835b9ac9b20d528d9c1d7061ec9c6521340d',
    'services/network/public/cpp/transferable_socket.h': '7c714a7205e9434926d827c040c29bb54fdecdf9f2caef5fa5199c0dc87a5be0',
    'services/network/public/cpp/transferable_socket.cc': '20764cb338322ef1e3b6c3b5d3b1b7d3e6e955b0cba58bb7d3192a9519c80599',
    'services/network/public/cpp/transferable_socket_mojom_traits.cc': 'eb86afff9b87b1446523a29ce1e31110dc4870bb8591ea832871e422bb7c9c29',
    'third_party/webrtc/rtc_base/synchronization/mutex.h': '91575b02c166bda9f61a55a73888100414ff33414e92f81eed3d3bd723dc43d5',
    'third_party/webrtc/rtc_base/synchronization/BUILD.gn': 'e4e7d9934c024903e6bbeeaa905227fa51b7252f10934803a57c6baa677adec2',
    'third_party/rust/primal_check/v0_3/BUILD.gn': '6007565c9b4a530bdb1a455b7f391a6b0b49302a423fda0670de2f62a479e79b',
    'third_party/rust/chromium_crates_io/vendor/primal-check-v0_3/src/lib.rs': '9f8d77f275abce70218c68fcf641116d5a863905cdbdedf63bff6b2636371679',
    'third_party/rust/num_complex/v0_4/BUILD.gn': '387fdbd7bfad6c06f433dac00f5b2561b9a0ba0881748f36f13484ec3b78ec15',
    'third_party/rust/chromium_crates_io/vendor/num-complex-v0_4/src/lib.rs': 'fa858da4b11ca29723f55579a52918e1851c725e05e8c031321456a5e86697a6',
    'third_party/rust/lazy_static/v1/BUILD.gn': '2eb90b8e06d3af599df7b1ba20c169624066f6f43751d33885a5c8b6d5d2d995',
    'third_party/rust/chromium_crates_io/vendor/lazy_static-v1/src/lib.rs': '680e2ac624b3000ba17e9c3d49138332c15c5caf3a0143601b4fc6d9fbd5dd85',
    'third_party/rust/regex_lite/v0_1/BUILD.gn': 'c55fe22a5bd9d3298eab807e6e68e33dd3c6df5456acfd77d848f17f816b3203',
    'third_party/rust/chromium_crates_io/vendor/regex-lite-v0_1/src/lib.rs': 'aa3521f75006a9addeddbe570412ef671fd7f4f05d796c55fc3815069a5329ba',
    'third_party/rust-toolchain/lib/third_party/crubit/support/crubit_support/src/lib.rs': '92fc21116e8000e4d4be17db18080c83b3b94e6cfbfb3b448c070c41080f72f0',
    'third_party/libc++/src/src/thread.cpp': '1a998bb19ddf1005203b53cfce97858cdbf2c9ec30da44695641e0f8a7617fe5',
    'third_party/angle/src/libANGLE/capture/FrameCapture.h': '8fd3e0c2c49a1c17860b34c30f7487ee8449084c40088e70f24d575b9c06695a',
    'third_party/angle/src/common/FixedVector.h': 'ff0f3938df85fc1f6bc414e88b0398267b213127531d481546eef13ba9db26e3',
    'services/network/public/cpp/permissions_policy/permissions_policy_features_bitset.cc': '23e4d107c1d3dc5f11209a2373d7d76afc22a649da1052043b35847924a4c316',
    'services/network/public/cpp/content_security_policy/content_security_policy.cc': '24f4e0ab596ba249547cf69675e8181aefad59421b5991d047b8aa94f537c923',
    'ui/strings/app_locale_settings.grd': '2f2ccaef9978ba59462701f32076cd0142cd86e7271f8f4a9819a1159733b406',
    'ui/base/dragdrop/os_exchange_data_provider_factory.cc': '31ee1bb9db655aa7ea044f3d0424ab0dafff7c11e57b975e5b5d80c13973d4e6',
    'ui/base/BUILD.gn': '5b31d5aae6bfc6a3561445bd2c9b0ab084e0c073fb2a152c7e1c498be2c3458f',
    'third_party/blink/renderer/platform/audio/cpu/x86/vector_math_x86.h': '776cd5a4563b2e020b44e495289547d0f49efda2548762383b1abeba29c154c3',
    'third_party/blink/renderer/platform/BUILD.gn': 'f75c241d7d09073c16de2cfdbd476130b3fe8522ac5ce51c1a4fd3ef36103b75',
    'third_party/skia/src/core/SkBlurEngine.cpp': '669ddec20a78d5cc8170706e7ee5b1e92fa46edb8a8866d17f35179fd6875d93',
    'third_party/skia/src/core/SkOpts.cpp': '62eb755303ba4380a3c9b1c775dff01a369c85baf7e66106b75851de4a3c089e',
    'third_party/boringssl/src/crypto/mem.cc': '38ae0d587e73f60c9ee09c84acc3c5145f909c83b26a6e1fdf7ab26d13c0ddbf',
    'third_party/webrtc/modules/audio_processing/aec3/vector_math.h': '62b6544f006d31072274d81f352fd82cd57b9e1ae30b2193f3e03463d9391b98',
    'third_party/webrtc/modules/audio_processing/aec3/matched_filter.cc': '73714cc1d01753431c2a5a6d05efad44fa85bc1dfbb98e461c68c657e622f81d',
    'third_party/webrtc/modules/audio_processing/aec3/fft_data.h': '33c45c409d9432df52b5c559eccac085c8eb8052baa1580616d28a0b5066989c',
    'third_party/webrtc/modules/audio_processing/aec3/adaptive_fir_filter_erl.cc': '8c4d958a9c3925ad67a5169f7235b4fe3b215ea630aa3ec4dc933527c15f4b82',
    'third_party/webrtc/modules/audio_processing/aec3/adaptive_fir_filter.cc': 'e760819bd42ba0047900bbe2644d632090743a81027585b474723b1212132d7b',
    'third_party/webrtc/modules/audio_processing/aec3/aec3_common.cc': 'e5545cb727c15ceed8e62fe6e18abafe9afbc161f0917bb4a4df2aa99a323d3f',
    'third_party/webrtc/modules/audio_processing/aec3/BUILD.gn': '177b5368375b60be5041f7e158184f01b178d896ad0bba3f7c9067730c225add',
    'third_party/tflite/src/tensorflow/lite/kernels/random_ops.cc': '9c74899363eb89ca2875d6257a328536093eef5b906e045d3afce759cb9ff7dc',
    'third_party/gemmlowp/BUILD.gn': 'ede2b796e54d518701667df8e0f199c0ba3c25099d8afc42bbbd79b70618e4e8',
    'third_party/gemmlowp/src/profiling/pthread_everywhere.h': 'f0b652a6a9defe83d1099b0a51ad58d7b055b8bfe61a913aa9ddd4408e32f8c0',
    'third_party/swiftshader/src/Pipeline/BUILD.gn': 'f6996f68fd5a6c106b96542891eae8ebb5107d9c048b727dd2e5349a0811dac4',
    'third_party/tflite/src/tensorflow/compiler/mlir/lite/core/model_builder_base.cc': '0f8bff9190efbaf267af3f1d3207a5771439bfa5ce914f508c731204cc7a6f03',
    'third_party/tflite/src/tensorflow/compiler/mlir/lite/allocation.cc': 'bd87fb228a9abf0e1ace4736348ec99a222975b18f87a691cd321338c77e7f06',
    'third_party/tflite/src/tensorflow/compiler/mlir/lite/allocation.h': '4cbaceee8c6b95ffc4354dd44d9677dde8fe8f977edadbafc528f500d02029c9',
    'third_party/tflite/src/tensorflow/lite/profiling/profile_summary_formatter.cc': '63610631c01e5fee014ddf95350ca7b43db0696a21519448ee0d472a4c4c1718',
    'third_party/tflite/src/tensorflow/lite/profiling/model_runtime_info.cc': '9a6edf838fe149c54efe0700bcdc2faf58dd5343f1370538e91bf5ed8a0e11b6',
    'third_party/tflite/src/tensorflow/lite/delegates/serialization.cc': 'f4e0d9879f02247efb23e8f7b4997796e3586096dfa5d2591f491528b46f884b',
    'third_party/tflite/src/tensorflow/lite/core/interpreter_builder.cc': '6df9f8539edda57344e922f252424afa65168d1462d88e810793f6bbceb88a98',
    'third_party/tflite/BUILD.gn': '31d7583c2433696ff21b52950b03de325d56df8077b1bf8403a07632e9f4c685',
    'third_party/gemmlowp/src/internal/platform.h': 'aee3e89fa60c3266d0636c68e90f077016ada9f45fa32b5bd0e76a86513873c3',
    'third_party/swiftshader/src/Pipeline/SpirvProfiler.cpp': 'b8d7874535e186e49fa2104f5fed40498eeacafc56b19d456eef82d851ad344b',
    'third_party/swiftshader/src/Pipeline/SpirvShaderControlFlow.cpp': '09ab0019908a8e22220fb104175c6874be5914242918b99e73971df33d4d20b4',
    'third_party/swiftshader/third_party/marl/src/thread.cpp': 'a7822e575d36b168afbdc36a4a8c1e75a3a99cace4debd44e3b6c8b9c3125ac8',
    'third_party/swiftshader/third_party/marl/src/memory.cpp': '9f6922ed1fa356601f98f702c55b5a6e76b81be9bf6b6b8886d88d50c6eb77d7',
    'third_party/swiftshader/third_party/marl/BUILD.gn': 'bb743c916462523a5555cdd9c0c07606c2d8ba172e6dbdda050c779c629bddd7',
    'third_party/pthreadpool/BUILD.gn': '09e11789eab05d34f5768b4ae5743bf5f3faff5c66da0f4adbe47b2501889c16',
    'third_party/opus/BUILD.gn': '436f0bfedbfc18c2a46f39f10667fe815e0aca6bf097e999930bfc36118deb33',
    'third_party/cpuinfo/src/src/api.c': '1b97568435c0c89bba9d3084dd6783dcb0a2d2958125fe983fc57f263d92ea30',
    'third_party/cpuinfo/src/src/init.c': 'ab4e4342540438bc7862417aba3c4f6d75a2a87bef99aaa5e2c0c9412b9ccc7c',
    'third_party/cpuinfo/BUILD.gn': '0e9d61e0368cce5d45e0ac15132748a9c36b2b0d4189d67d3a8a54db1d83afe5',
    'third_party/farmhash/src/src/farmhash.cc': '13751fdbc92b7a08670956d5350d288b8fd30f0f1eb83e1b19059d6435a4ac51',
    'third_party/dawn/src/dawn/utils/SystemUtils.cpp': 'b62b16e0c37ce9e1bf349db145ed9d5468d3068fb5c5bc0379b936df66671945',
    'v8/src/base/platform/time.cc': 'f6273ee921bb880a03571b78c26d87d4077b51fff8c1f9bc4f47f7570868aebd',
    'v8/src/base/sys-info.cc': '1bddf26ff8424543a1be79a4dfb8c83d977f7d2ab101c90e13fc23f9a64f9b1c',
    'v8/src/base/once.cc': '10ca64fffb257aadb05e8cb5b2d9b86890773986c73cf1a21d9b939f586d4bd1',
    'ui/gfx/mojom/native_handle_types_mojom_traits.cc': '733b88bfe111d8ebdb961179e094b1a70d01b885410871704c8a368431c713cb',
    'third_party/webrtc/p2p/base/turn_port.cc': 'ba5068c6bf23b00bcf9634485fea3251a009c4d4ceb3430c9e6927e41009b8b5',
    'third_party/angle/src/common/string_utils.cpp': '5e64535b45efdac784650c84c6de016454be91c9711f0eb1dde5a89cf6de0df8',
    'third_party/dav1d/BUILD.gn': '855545b101e94030da1ad77810f9dd36fcfab56c7d01437118079e871a6af5ab',
    'third_party/ffmpeg/libavutil/file_open.c': '67c5c007f53735f9d6fdd64fd18c5d1098b792b6eac6a1111b8dfe02f653a0bf',
    'third_party/ffmpeg/BUILD.gn': '23753f7fc167adf7387e796b5345c5f3cd812ed0f446b09fe251927a22771989',
    'ui/gfx/text_elider.cc': '03279de4efa4a110102effad6f6e7f42f8a8eedad63107b21e046f85990f7999',
    'third_party/angle/src/common/platform.h': '6c839dfbe39dfb6453b4cd8a0f5151d9c8d50be9530151f6562a6a9b3de57d88',
    'third_party/angle/src/common/mathutil.h': 'bae2f32ee969ab9583079f2b7bd8897e6a9069eb23420138a1c2429a537226cf',
    'third_party/angle/src/common/tls.h': 'a5d3442d49b3ae9cb8a55b6150a215cbd4e640865cd90800158c95b2bdd8a783',
    'third_party/angle/src/common/tls.cpp': '5d36be101bbea5d362cc1e9a3214ac944f45a8300a69a3bce0cf5a29e3dbe4a1',
    'third_party/angle/BUILD.gn': 'f6f03b3de4d2dc79e4c4fc8cf13c5bfd6181b4527987d7bb080e1e60b082aa0b',
    'ui/events/keycodes/dom/keycode_converter.cc': '78d06ca83894c014fc88fc60eb275c2786481810e647cc1234820af39053a824',
    'ui/gfx/native_pixmap_handle.cc': '22689dabcbe126caaf03d64cf708bfe7b2b097f430a10179febffabce1067717',
    'services/tracing/public/cpp/perfetto/interning_index.h': '0ae463cb552344b9b7d55954920232398aaed7d2466b9ce9a5cd399dea7961a5',
    'services/tracing/public/cpp/perfetto/metadata_data_source.cc': '495999bc9de9627dcd0ea1c4a51414f4832c049b34edb99c293fc7d6a5334787',
    'third_party/webrtc/modules/audio_processing/agc2/rnn_vad/BUILD.gn': 'c2e57563cdf25487949ed6916600a89e0a087b4f87be0b8094d845eba0050955',
    'third_party/webrtc/modules/audio_processing/agc2/rnn_vad/vector_math.h': '4fcc1e06ffe291a1d3814e0ce5826b38537b534f8a6891d4221fbe3b8f15ec9a',
    'third_party/webrtc/modules/audio_processing/agc2/cpu_features.cc': 'e349f99aeaa3ddf4c34716e3ef4ec7fee97e9be33ba22af3990d7729e8a0b9c7',
    'ipc/param_traits_utils.cc': '1c16957c701bca0a4a830ffb3c1828da2b6137f11a6dc5fcf19872bd6333fadf',
    'net/websockets/websocket_channel.cc': '0b98036ff25594ecc0a590d8f9500c2b9565eab51f306702103d405ca6c63b98',
    'net/dns/public/util.cc': '3c13b39cb56b8248ecce54f248e7d639841bd0f783d0e9671ec2feef6de5e23f',
    'third_party/rust/sfv/v0_15/wrapper/BUILD.gn': 'da26b6a1fddca9c5161c639c24d252a39a809da4f39a93a92023f050f64a2b9e',
    'third_party/webrtc/common_audio/BUILD.gn': 'c3a27f67638e3f87399bf5424794d10310a0a8ac59a8b0e3e6287406695929f2',
    'third_party/webrtc/common_audio/fir_filter_factory.cc': '2126e889eabd21e96a6104ff368dab29c1a3cbbaa283a0d62b3219107523aa9b',
    'third_party/webrtc/common_audio/resampler/sinc_resampler.cc': '46d31828695b45ba75ed455ba05fccade490da2c1ea9e314bdec5e1b6fc66e4c',
    'third_party/snappy/BUILD.gn': '31dc37899f1392b0fd6d015a067dfe9f6891a5c31474739a1caebaf7e7864fc8',
    'third_party/snappy/linux/snappy-stubs-public.h': '4b85e91fc8a1a6a967dc3a1065ae1600a2e3fadec35c9fc8cb44310283cbbda2',
    'net/socket/socket_options.cc': '8a97f5fd20e166be884826c360a2ecc443c5e74f7d3b2a087020301119b4e127',
    'net/http/http_auth_preferences.h': '1b41df144c5ef87f0b484c5ee53cb6b38579e4a7eb7d824f47ae0b94a0903b5e',
    'net/http/http_auth_preferences.cc': 'dfd9a1bfa8d06195b72e87fe2276ac9698699bab69bf8a3627e4cd91c3e792bf',
    'net/cert/cert_verify_proc.cc': 'b820ab2c46df0dac3d8502b0e388aea2be1aee40fb0b85e0c2fd3b6bfc91db08',
    'net/base/lookup_string_in_fixed_set.cc': 'fd4c2a2eae4de9b3965d3d476707da89034dbe6a8fe32e386fa35a57ea8463e4',
    'net/dns/dns_names_util.cc': 'cc13fdeaa87730a3ab3c879715a7667ee02165c0b1c7aea208a9d96d6fa5fd94',
    'net/dns/loopback_only.cc': '503e16367dd1b6c592dfa0c2cd709e32682ef81f4ef52db8819a7a42f7b9014b',
    'net/dns/address_info.cc': '7197c4467e9729dc02b80c6b23da58ef8a94d7a67a2a291f47599548402f555d',
    'net/socket/tcp_socket.h': '7d685e5b4290a7c484f3d9f6e769ca1cf45a5f41bba25f86f23a107c1cf07fc0',
    'net/socket/socket_descriptor.cc': 'ba04b22f8fda15df0fcc89bda64188ff7d7fe873a12039c038313ed43cefe96b',
    'net/features.gni': 'f4d52e6ee97678da4e198502c2691d0d603ebe931f98d779699c2c1e387faae4',
    'net/base/ip_endpoint.cc': 'df5328a95cbbe7e5859ef96bf03d7f549b07194d742d4b706f1ddb33761d3dac',
    'net/base/network_interfaces.cc': '04eaea4ea140838cb0f0598aa01e7c0a25d3b89631900e71a29cebb159a58753',
    'net/cookies/cookie_util.cc': '659f1db784a243eae768d2af6d8705d2f99073b5cbfb73ef02ddc7e57b72f4f3',
    'net/cookies/parsed_cookie.cc': 'b1efd075b3356d30c7a79812b6756aac2c303284fe4a46116471adb2194e91b3',
    'net/http/http_content_disposition.cc': 'e1e84d62467993b4bb37a2e2be6e6428517f87c391a3250927e41fa1184f0808',
    'net/socket/udp_socket.h': '2f0335d2cca3f63952c0f0e1f66ce63138dbf8a1b0d9a9e8278b76520c587d0e',
    'net/base/sys_addrinfo.h': '40cd6b4f36f9528f8bea49fe32795305ab3270324f7f6ebe2ffd3d0f9a28785f',
    'net/base/file_stream_context.h': '638fbb982da2cda622fc555d28272e08ccbdbde9f9748b6ecbef05d08869e67b',
    'net/base/file_stream_context.cc': 'eb1c646ea8c26c3363caa39b65ca7295c0d08aa01c4071ed8ca5e733e0161c30',
    'net/base/filename_util_internal.cc': 'd9450e0b8ee057edf9f4ed97430faf1950c7e18b5aa5708d71f0ff0a67733ae7',
    'net/BUILD.gn': 'c887d0c1a40d1eb482a3240a26bcb5bcab228dc370a809171571e2597ecc4a8e',
    'net/base/net_errors.cc': '088e9a4414ac079b270bed46cf15956aad513c4274ff51d1b7bad3cd481598ee',
    'net/third_party/quiche/src/quiche/common/quiche_socket_address.cc': '6fa1c38d639055a520b275dc9310576129397c06ac789820d05ae637af081f97',
    'third_party/webrtc/pc/srtp_session.cc': 'd873ba994ec1d90b4d95ea0d438a0d03ed237d3f717261e517ac9897d2f559e2',
    'third_party/webrtc/rtc_base/async_udp_socket.cc': 'b743e17cea8fb3b77b383fe318c9e23cc6a9205e2c505f1beaea72fe8f4c30fb',
    'third_party/rust/sfv/v0_15/BUILD.gn': 'bde568bf19d22a26c9e2687614865f615a505f3cdab859e61dcd45c3fc1b6167',
    'third_party/rust/chromium_crates_io/vendor/sfv-v0_15/src/lib.rs': 'fbb756f069c53c3835b2d40468cf976a6669e7396eb2404f15f632c4c20e5e5e',
    'third_party/skia/rust/exif/FFI.rs': 'b76752b47f76cbcb28e54c7e8acb1f8eb61501d35ecd6199aded0da9955c3643',
    'third_party/skia/rust/icc/FFI.rs': 'f573b1d03a7ef042c2dde6d43396f17f6612c75a6e3480b423bbc237abd35cb6',
    'third_party/rust/base64/v0_22/BUILD.gn': 'df9f97fcc074324533868a50b22703938916d79f02b80bfbb0353baa787e6f52',
    'third_party/rust/chromium_crates_io/vendor/base64-v0_22/src/lib.rs': 'c4db7bd31ace78aec2ecd151cef3ad90dfdc76097ba12027bde79d3c82612f7c',
    'ui/gfx/geometry/linear_gradient.cc': '00149e6934cfec8b3f052b37aa39122abdf84b4cb1c135a93d0ac5b08a37ed87',
    'net/third_party/quiche/overrides/quiche_platform_impl/quiche_iovec_impl.h': 'b048dd4f87b800305cc465b1b4ad02a90230f17e8f9dd7d775054c86eaac4198',
    'third_party/libsrtp/crypto/include/datatypes.h': '93bc0558f47ae0af8ecfae9ec5013c9cd9c6ab99222ad1a993fa225d809a4450',
    'third_party/skia/rust/common/io_traits_ffi.rs': 'b77d393826cb012a44a339d04b755022a675e4104eddd3f2682cdc263577a760',
    'third_party/skia/rust/png/FFI.rs': 'f83028ac8e8e9f8d8bb0c408dcbec4330b397ad567fe7466234a7bb9204dfc3a',
    'third_party/skia/rust/bmp/FFI.rs': '6ba016770e9f33c40d4cb27c1a0f19a65d8159b6698e5b9d5a0ebb16933d9dc1',
    'third_party/skia/experimental/rust_ico/ffi/FFI.rs': 'c74dce5edabd614a11f077f5f38204cc9598e487f16ac331ee18070f4d956b6e',
    'third_party/skia/experimental/rust_jpeg/ffi/FFI.rs': '6770ddd2c15ec3d1e61407070bde376269fc52023bd7757c469fca5460694b69',
    'third_party/rust/jpeg_encoder/v0_7/BUILD.gn': '9ef475479088f5eaf11c696b438ec7d125879a02aecf36cc8c626a3fd13c9048',
    'third_party/rust/chromium_crates_io/vendor/jpeg-encoder-v0_7/src/lib.rs': 'a5804c3af11b0d30c35f26a25fc2cda5d5f7b5f03f26d956893bf96307fa2085',
    'third_party/rust/zune_jpeg/v0_5/BUILD.gn': 'aca802a1505593d94a0e0caa041a5c890c7c30234cfa6aa14c2beddfe5170a4d',
    'third_party/rust/chromium_crates_io/vendor/zune-jpeg-v0_5/src/lib.rs': '7f8205dc363875596adbf850ca59de70be5acfd3da0cc2aa540f9ffdc092e98f',
    'cc/tiles/software_image_decode_cache_utils.cc': '3107023e989deb0ee145bcc40df3691bbc01607a77246bc700bc776847747cd0',
    'skia/ext/SkDiscardableMemory_chrome.cc': '028ec434731fab83d6fe41816ff397462567f6f9215a7d2aaf7c5ad04eaf5169',
    'skia/ext/SkMemory_new_handler.cpp': 'c7730069c0e1dd883c1275ee4e80bf07d98761dac57f1b7da606096ab11be732',
    'third_party/libsrtp/BUILD.gn': '47f440e684885e018658498844a0ed45df689a511425e0adb3ed9c99a01f4ca8',
    'third_party/skia/src/ports/SkFontMgr_custom.cpp': 'cf188c76632d355fd8def61a994db11dabcfb909e16ac041a8d87e84ca553698',
    'third_party/skia/src/ports/SkOSFile_posix.cpp': '04ed844799c4773b4cf976090dfcf062553c9885c89d6da2190bb70cb780a571',
    'mojo/public/cpp/base/read_only_file_mojom_traits.cc': 'dad27b274b3ddebbadda25ab19ce56ddf89777062daba8dd9740958b2d5153fe',
    'third_party/rust/image/v0_25/BUILD.gn': '7e4c22cf475df0f764019d2914796b1203f607529759852ef09346d102b13d11',
    'third_party/rust/chromium_crates_io/vendor/image-v0_25/src/lib.rs': '6e47fec523655d8881a7d638045062f3b30f28e13a0ab041cdaf80027b6156a3',
    'skia/BUILD.gn': '8dab5d0b349107e9f599123676f1e7f9a74e793ee2f8abb5c1ca7165abf9e68c',
    'third_party/skia/src/ports/fontations/src/ffi.rs': 'fbccc6be9e4638281145faf539dffdd8d214cebd507d76a83a353b71521347e5',
    'third_party/harfbuzz/BUILD.gn': 'c8957b6cdef06839cdce2fcfa4d7de323cc721e70bed2958f7f60496b301c801',
    'third_party/harfbuzz/src/src/rust/lib.rs': '033c3f378e29af2108763baf5f7af2bff2adc45ede38bee175a778cf4b6d43ec',
    'third_party/rust/skrifa/v0_46/BUILD.gn': '0b98d2e6a215dc4b4d9120b22f847b93e46db136b89c7aead673bdd6143c5c04',
    'third_party/rust/chromium_crates_io/vendor/skrifa-v0_46/src/lib.rs': '58ec3caebee28d82ed6ea36f6b12d3359145b1ba4755b69d99538fddd82ddb1f',
    'third_party/rust/byteorder_lite/v0_1/BUILD.gn': '6e16ca40401cf106fc0d99cfe3e1eaee237d84fda4b544a9c79a6ccd8f3010e5',
    'third_party/rust/chromium_crates_io/vendor/byteorder-lite-v0_1/src/lib.rs': 'bf73dc14b78c0e331d13e58872baf93d1f7fb11bbd750e95bd5c4419867834ed',
    'third_party/rust/png/v0_18/BUILD.gn': 'c0b8b5c6ef55f6e2ac5826f2b76ef148c2518b212c5802125f879c6fadbe3a17',
    'third_party/rust/chromium_crates_io/vendor/png-v0_18/src/lib.rs': '005d353ee9ed314a45ea9b85ff906cbc3bd57a7273c0d0360428c90aa460b4a8',
    'third_party/rust/moxcms/v0_8/BUILD.gn': 'c76eb0c7c6ed2744f3099714c11197220b4829ca2591abb1bbbf564f7149af83',
    'third_party/rust/chromium_crates_io/vendor/moxcms-v0_8/src/lib.rs': '1718b0bec3804b289ccaf60423df92a066c22b53b25cf121fe63421ecdbf1a9c',
    'third_party/rust/zune_core/v0_5/BUILD.gn': 'c98d0819207a321ad2628836c030bc5ed790b181195de57bbd79017440749bea',
    'third_party/rust/chromium_crates_io/vendor/zune-core-v0_5/src/lib.rs': '6c41d2ae4c535469e5421eb38a8f96b6ed735b4eb4c2d5b756b57575225c337e',
    'third_party/rust/harfrust/v0_13/BUILD.gn': '2a68db9205512419b217b090627211f4a77d38886c3673c932edc8f2fca671ec',
    'third_party/rust/chromium_crates_io/vendor/harfrust-v0_13/src/lib.rs': '6f5abe41f8c5dd2576fe6e38b9505d58766a75f6ed29bf17ba2846eb61b5623d',
    'third_party/skia/src/core/SkThreadID.cpp': '7d179b4342f62049608b6f737a83a43c806f98e0506ec0916260b14f9ab66d38',
    'third_party/expat/include/expat_config/expat_config.h': 'd2dc338829c92cfd73fcad53eaaeab004260edc1b3331ea29be42a081684d285',
    'third_party/expat/BUILD.gn': 'efe6d8963001dac722c293cfeb70a023bd4f4f6909f2ae62f6bb3606b853f86f',
    'third_party/expat/src/expat/lib/xmlparse.c': 'b403e490b6b9d7e1d6567759244f7c3129f068ccbb5af56c11f9549b5fe4b820',
    'third_party/rust/read_fonts/v0_43/BUILD.gn': 'cbe16f408dd40862dc408f0897684df083d17f98c69ac275f92dc9ccac6132b6',
    'third_party/rust/chromium_crates_io/vendor/read-fonts-v0_43/src/lib.rs': '4836f3e8cb411e923f9d162f508be2955360850ec9aae3cc172fbeadbae8c38a',
    'third_party/rust/fdeflate/v0_3/BUILD.gn': '013b388f00e8d497164e8fe62cfa1f8f8084460f7c08c525631a52add4cf062d',
    'third_party/rust/chromium_crates_io/vendor/fdeflate-v0_3/src/lib.rs': '460007dd0bcb1a3de86b339de2aa5c293270ce5fda280a1437b1ca67205d2c08',
    'third_party/rust/flate2/v1/BUILD.gn': '33534d81021b3a101990e0ae96b7ac53926e696ac19a5404ef0e163ac74e30ee',
    'third_party/rust/chromium_crates_io/vendor/flate2-v1/src/lib.rs': '2882b6e13f9e0cc88928fea44882ad4469ba07947384c7849413591af29f05a1',
    'third_party/rust/num_traits/v0_2/BUILD.gn': '0dab8a34680767f13dd54cf855f18f61f366d852576bd7aeb7fd62358dd90bf3',
    'third_party/rust/chromium_crates_io/vendor/num-traits-v0_2/src/lib.rs': '00973c9c52fd607d6e4b1da4ce4d5caa7d1bc39c8cd6f5d64878075766c8ad33',
    'third_party/rust/pxfm/v0_1/BUILD.gn': '73000cac35feb9b133f699cfbf0fe5a51dc8f1cc5ed95cffe1b1ac7fd53d4bde',
    'third_party/rust/chromium_crates_io/vendor/pxfm-v0_1/src/lib.rs': '21cbd35f49dc3214d91146c84ff3e06d3e817ce0e7839f3d42ea41a0610f1cb3',
    'third_party/skia/include/private/SkFeatures.h': 'd20d246f13400fe5a0e9f335611d825f936fa469e043e967849db673476196d1',
    'third_party/skia/src/core/SkExecutor.cpp': 'a3d948ee4e1f790703ec9d5e84d7158f402aa1ef218766b0b6b698a0e3c0d951',
    'third_party/skia/src/core/SkSemaphore.cpp': 'ea81fa92ee09c1f8074c30611ccdd981379e1eb94456e6b69b3b9a25fe5039d3',
    'mojo/public/cpp/system/platform_handle.cc': '9fa479a2b5ee7ec3e17359c212a38dcd4d73d65eff2fcce5c08565190124889a',
    'third_party/rust/font_types/v0_12/BUILD.gn': '5c2d575af927a6955912248b2cde38ed2b3ead47fff1c4c9a57f678036310d06',
    'third_party/rust/simd_adler32/v0_3/BUILD.gn': '0ef5fea3dbc86bfe577d9067cf479afb9c5ce78ec244c1ba8772b98250861b53',
    'third_party/rust/crc32fast/v1/BUILD.gn': 'b577dd96255b7c6b4bc2693b6d51a667fafef15085dd84649006d290c548dcb5',
    'third_party/rust/once_cell/v1/BUILD.gn': 'f6f759c0d2b38d6f3366478401ae05b06d672f55e69e75f0fb47eb617f2472dc',
    'third_party/rust/chromium_crates_io/vendor/once_cell-v1/src/lib.rs': '9868277311543bf4a22463d41948af6e810feb40fdd7844d47893eeab1780215',
    'third_party/webrtc/modules/rtp_rtcp/corruption_detection_extension_cxx.rs': 'd3b5f571ee86151fdda52c82692ced4b25fcd444e700582e9c3d5639e9361722',
    'mojo/core/platform_handle_utils.cc': 'eaff2420829d9f7bcea03f8ac1222ad39897925163d643bdf959bcdc413611a3',
    'mojo/core/ipcz_driver/shared_buffer.cc': '3804209d888c6efd904bb9ac3abfadfb0becb842d3f434049894976420bbb366',
    'crypto/tpm.rs': '4660019521e15c7c1ec9efdd8a99f3e1bf0c0d5d9eacb19e03a1ca2e4f97deca',
    'third_party/webrtc/rtc_base/socket.h': 'd1e7daea2b3eefeba70bce0ec21d0a0d7e601909b70ece1132ce7e9778e4c1b8',
    'third_party/webrtc/rtc_base/network.cc': 'bed130720eade6142e9868690a738106f0517ef40af388b9154eb11b89fd1bc8',
    'third_party/libwebp/BUILD.gn': '2ea81e9a0c3d0bfd4434369be3d95cdcd3fba72a4907d47b2d934a00e71ba093',
    'third_party/libwebp/src/src/dsp/cpu.h': 'a0dbee90f1d7187abf8cf5e6ec2b1a91aa86c54972405069e0d28fabfe3fedb3',
    'mojo/public/cpp/platform/platform_channel_endpoint.h': '3d26d0e1b19534639212ddba42370de512f1701a706e5b9a6a63932e1cee0e5e',
    'mojo/public/cpp/platform/platform_channel_endpoint.cc': '65f0385f7d7442d0610a08816e9bb5548f1a6fc33dede615dbd168a3374362c0',
    'mojo/public/cpp/platform/platform_channel.cc': 'af834d21b74125b3096e4feb5c659538d491c1aa8dd92fd9aa2be3d36e7f57dc',
    'mojo/public/cpp/platform/named_platform_channel.cc': '516d470b9f535b905404fe33e02dfa92fc4e6b9983c3d60a674cc6a371fe8227',
    'build/config/ozone.gni': '84edd6072e1c69b9132514bc3cdc526cac8f95ca730a6665946cb25f09900c09',
    'base/i18n/file_util_icu.cc': '1787d8f68bc7f1a2175a44cb0415d38178658c334bbf9c24ea2df3422f66f7c7',
    'third_party/rust/icu_provider/v2/BUILD.gn': '01b97bc1e4e6b28c1c541d544c0a06cecde791aae45e0069764f7e9995b73862',
    'third_party/rust/chromium_crates_io/vendor/icu_provider-v2/src/lib.rs': '5254196453edf9c553b6586dff295c74d09fda391556b686def470455a4dbe40',
    'third_party/webrtc/modules/rtp_rtcp/corruption_detection_extension.rs': 'db1c738e5e7a10da9c46db3eaead9989841f8a62783de92f72e5bc9ba458678a',
    'third_party/webrtc/rtc_base/socket_address.cc': '62d4d8d099051022667003d1dbc82999af51435a38a212d82fdb3bcf55f71325',
    'third_party/webrtc/rtc_base/async_dns_resolver.cc': 'f0fb11041e0620439767539d78ea46c67a2a1ecf494aaa9697310e6c80426708',
    'third_party/webrtc/rtc_base/internal/default_socket_server.cc': '5d2cb7018ceedee21a2a96b0c983cf277e9a08e84be7e701f58d4d8c743c85e9',
    'third_party/webrtc/rtc_base/deprecated/recursive_critical_section.h': '5775f11e951985a290780974a38fc4a1afe9558184b18580adafc96c1315da08',
    'third_party/webrtc/rtc_base/deprecated/recursive_critical_section.cc': 'e183bc54d08b36dc004b6e13999871b59a1c7a242a033bc9344a988e3639f687',
    'third_party/webrtc/rtc_base/thread.h': '2c5ec369b3298f25e7ea57b3e69b999b5e7e1a3876a3f09abb0d36b08d6c1a78',
    'third_party/webrtc/rtc_base/thread.cc': '8b76b26cf5fa5f636eebf5bcb86e96c2e02172e23e0f91b235ba868f87b0829a',
    'third_party/webrtc/rtc_base/platform_thread.h': 'dfcdd03149d9481d924c0b47907b768c4878975d8ec430c7a3fcd3c4c82570e3',
    'third_party/webrtc/rtc_base/platform_thread.cc': '37b5899dd0368145242ce251242ecd140bb37208a6bf00a6fcb9daea5d740e83',
    'third_party/icu/BUILD.gn': '5decb2ff44125e6e95d3f6fbc1b3527176d7f2a6536d7fbdd67ff30768268220',
    'third_party/icu/source/common/putil.cpp': '273b2d51249908744815a91004751ab81ac852eeadbdaee0de59c29cf14cb032',
    'third_party/icu/source/i18n/decContext.h': '50103f4fb1481307a89a1a90d279f393d120b1a014f559e4e1528e89f9838447',
    'third_party/icu/source/i18n/decContext.cpp': '2e8ac07bed092bb7027bc6579c9b6630beb5cc281f194a992f5ab9633817038d',
    'third_party/rust/either/v1/BUILD.gn': '9bb5d32f618d5c3f32911f541acba53473cb82fda728339718456fbd08fad2cc',
    'third_party/rust/chromium_crates_io/vendor/either-v1/src/lib.rs': 'df570c5dc36f9539611c7702d58d1490133a3c86daa6a347f17582285250c059',
    'third_party/webrtc/rtc_base/ip_address.h': '5bcdbc5f1450c25ab194617bd3ffe87bfbeea6970b7aa442d9d527fa72f87049',
    'third_party/webrtc/webrtc.gni': '12246524fb3f041e4230ddfa8ebbaaf037284af26adb8ac98cecdc4830a60845',
    'third_party/webrtc/rtc_base/BUILD.gn': 'be6bda98f1ffb36893fb741114525a692291e230f65830bf354ba7b4f5092cc4',
    'third_party/webrtc/rtc_base/net_helpers.h': '82f248c714071a78d43eb6efd9527fc5c71092c37c7928c29d5f2f77ba2a14df',
    'third_party/webrtc/rtc_base/byte_order.h': 'd74a1f3350565bf13d77c1738af78fc1b7edcb3dfc6d7f9609d4ed6a60634ceb',
    'third_party/webrtc/rtc_base/ip_address.cc': '4741ac4a2469d1a80a3562d63b9db30a0560852ef7780af5f47d2417df1f6ae0',
    'third_party/webrtc/rust/webrtc_import/lib.rs': 'f9ae25050af9d7ad95a1467f48595155c5a3952c34752424a250ca2a025d264a',
    'third_party/webrtc/rtc_base/checks.cc': '047a90b51b374d0f79c2066d5bdb387afde3df277c917a6217ccd9141e66cf90',
    'third_party/webrtc/rtc_base/time_utils.cc': '1d1583c421ace18794a935d6e9eba61b55a346dc4be9c4aa91d28dba77be7f71',
    'third_party/webrtc/rtc_base/platform_thread_types.h': 'e4c32b5308c63e9866221d1a39e15fae4430c6431ca97c1327b9c48391959086',
    'third_party/webrtc/rtc_base/platform_thread_types.cc': 'c3f57298b272df5a1e130f0f7e29efe1df8109c50eab642f4066b2639f77b784',
    'third_party/libaom/BUILD.gn': '93f98c8f8e9fa67a89afb3d057882850396fb8b3f39528ecce9b833dc2796475',
    'third_party/libaom/source/libaom/aom_ports/aom_once.h': '085b60d0cb6c1e9058ba7dce15099f51c69ec2ea1deb8c70237890242ae6f601',
    'third_party/libvpx/BUILD.gn': '3f0f12f30428d469aaf0bc0a3df02b9c713058867ce1b0e97ba8cbae640d25b5',
    'third_party/libvpx/source/libvpx/vpx_ports/vpx_once.h': '483f46db1243752050eea0fd7868a6ce577276f3ed0df626848c03d7b3fc3de4',
    'content/shell/browser/shell.cc': 'e8a4d99c960935f82d7f8936f915b5aa66caa1666b158071871c7afeedd52024',
    'content/shell/browser/shell.h': '769100e788d397f2abeff6bdd1164f529ef5de8cfcf47b03fafac64abc020472',
    'content/shell/browser/shell_platform_delegate.h': 'd24b0980697406f5a6715249ba1a2087a0ca6828a458d0aa138b41584c28cf9d',
    'content/shell/BUILD.gn': '8b952574b939aa81d0dba0113206efa708b3f1c3718ef874aadc2a7b2a4eb13e',
    'content/shell/app/shell_main.cc': 'b14da473f368a9a7bdd64e698573f67ef43fa791ee3e58e70eef98e71a4b66af',
    'net/socket/socket_descriptor.h': '586aa449a4980f398878279392c32d7cc80c1768e55a7faa19682578b3de4686',
    'ui/events/keycodes/keyboard_codes.h': '1a358e282acc6fd8bbb14bd68c159d8b4149b80cef8f18117c84e4b19419e508',
    'ui/gfx/gpu_fence_handle.h': '2a497f9a27c760499947d65fe1dd026b91b70efda58223652e79b8b1f4cc4231',
    'ui/gfx/gpu_fence_handle.cc': 'c35171057ec4b94e1cf57bd3bbf378f4e6efba7a8b76c48c48bc36846fa12133',
    'net/base/ip_address.h': '7f9aaa37992dc7efb49d1769bb00c111904458a928e45c3c0e8bd433b3eea704',
    'net/base/sockaddr_storage.h': 'f11db8dd752961a5f65d21e6477d9e3b1f29f526a5097bbc09528a87ab7ff192',
    'mojo/public/cpp/platform/platform_handle.h': '2f7d3a39ed4211ef714aa3ab99e320bc2631743ad78d293d52ba72d1f8dd7a70',
    'mojo/public/cpp/platform/platform_handle.cc': '739384bedeff27167d0ded8c0cda533ad5debd4da4ccc136af979b3634bf63eb',
    'mojo/public/c/system/platform_handle.h': '1a1fbb42eed7bb6119ff0a132acdd8beb133535e8189b57c78f69419ef764f1f',
    'ui/gfx/native_ui_types.h': '24a0b53bf57294c1703d09d5c56a8d4487098edcee496425b21387372747375d',
    'v8/tools/run.py': '76c9bd9c3bdae23ab13572056b9d320f3b2298e015bd3f5f1c7bf6265c0be67a',
    'third_party/dawn/tools/generate-sources-gn.py': '14f602dc2067f3fa987e69d6f3a11c2cd9c57292caa5086560e9865dae5972e5',
    'v8/src/base/platform/semaphore.h': '6aaab37e3ba74c5ecaa867b3403e2ad676457f5731bf0de4c2e41bd9d9ad49ba',
    'v8/src/base/platform/memory.h': '056e2e56ee4c1a93322f71031cd172e274ceb1456f21ef8bd1319a06ce3afbe4',
    'v8/BUILD.gn': '7d5f28ecf364619c6ae191c575ee8d4f07015be64c370aca8f091ee036167aed',
    'v8/tools/metagen/compile_flags.py': 'ee9851b7c526197be49c912bea9b42f7af27e107ad868087ee4af76b5a7de3a1',
    'v8/tools/metagen/metagen.py': '6eb54d03b2d438ec7c1c87475bcee603357064ee8d3a9b11a1bbde5c030c4578',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/os/mod.rs': 'cb29e8073290ba65979e7c7722d1eec3b96889e34f93a15c97b852f749576ee8',
    'base/files/file_path.rs': 'eee1e0a0b1ad69341a8c8cb5b4e9f8f497d733c137aa3f7dbde68fcac09a109b',
    'components/safe_browsing/content/common/proto/download_file_types.proto': 'ace4dacd90bb291ba4c22f23e6461275579ccedc0891f0aa82d4390d3ae61d6b',
    'components/safe_browsing/content/resources/gen_file_type_proto.py': '5c2687d818f10d1161feb273311dd053ee439ea6824e394c1a7169dbe5d35438',
    'components/safe_browsing/content/resources/BUILD.gn': 'e99503fa6d78fc547d5b1e8f0b7be1437c2d84979da6ed4d84be581dff3a70d8',
    'components/variations/proto/study.proto': 'bafeff8e3ba1a19752c39e50f15bae2b982e00a2780232c4d02c35758a4f6429',
    'tools/variations/fieldtrial_to_struct.py': 'c1ef0b90547489767453a76512ea8f959f1d93c3afbd895604a0f86a3463290d',
    'testing/variations/PRESUBMIT.py': '56efb93e5199111cdff6fbdc8cc42c3570aad63ef82ab98aecd888447fb25326',
    'components/variations/client_filterable_state.cc': 'ab33f0956fdbc3a2292e80fe031c1e67db96c9224cb8c57c7f97943c8f5368cc',
    'components/policy/tools/generate_policy_source.py': '5c98abe8c3109e0f87f3857b138f3b0b40b07e472e9e8c2aa0582a1773eed1c4',
    'build/rust/gni_impl/libclang_args.gni': '6afd3aae3f9873fff0e0944514739151b4856fc19624f06b9f693cb5500b982c',
    'third_party/rust/serde_json_lenient/v0_2/wrapper/BUILD.gn': '70823f6f3518b5d2c7505a59f09be7230bbe95c7c37a9949a00288fdac0eb075',
    'third_party/rust/serde_json_lenient/v0_2/wrapper/lib.rs': '0e00086fa7eed44990d09978fd481167db6044ac1c5d2c10da65c15e214c2e26',
    'third_party/perfetto/src/tracing/service/tracing_service_impl.cc': '7f22ce5f033edd78f0bb81953d44c473b82fefa0db8bd478f12a86f6bc245d8b',
    'base/trace_event/process_memory_dump.cc': 'e3f8edcd27ca5b1c74ef4ca569e158fe283b5c02b1a135d8e11b7c062e2f417e',
    'base/files/file.h': '9f14d7ae8876aefc5b2c240814822d5a503c595a29f00656bc7690d744465fd2',
    'base/process/process_iterator.h': '65c4c4bc46822bf489e6c5bb31ee366de8454b16418b1b37c1f87b6dcac24411',
    'base/process/process_iterator.cc': '36364cb42578682338e3842caecd2de4e0e3b7246a08eeb3302a5f32f9337cea',
    'base/process/kill.cc': '69dfbf4143ea6bf21f51a1e3333985d4b8bb6d107d26464b2e30d50eea2a9b11',
    'base/trace_event/malloc_dump_provider.cc': 'eb0a7c37d9d041cbfa1f4d575bb1ee750d00f1a954b390661c07df059c635c23',
    'base/path_service.cc': '72b079e8e471bd896b2080cf1dfe13f469d66f43e13c40da88767ab2cf46d724',
    'base/base_paths.cc': '6370d403ef63f5e94bcd252fdd3d0eee858c671275d6f44873745adbe7c4f7da',
    'base/native_library.h': 'c2eaae3baa116ade56005ad1dcb1e14049df28519d9f89b506d664e193175ca2',
    'base/files/file_util.cc': '3a882fea594885cc3984a2fa270b95e1e91c19b208bf79cd8f4c2d626a9b84aa',
    'base/metrics/persistent_histogram_storage.cc': 'a4952a6cc19495cd5b87e99c2eb69d160431fcfde6baddc31bffb9edd7589a69',
    'base/memory/shared_memory_switch.cc': 'f00cd09c7eb1dd1c8064423d90c2e08a87eac38f25d0b3d878a251a6ff934f06',
    'base/process/process_metrics.h': 'bfd9dcd28d394d0969d970182c666cdc4b68eaeb7a143a91ef36e23fbb93f354',
    'base/metrics/persistent_memory_allocator.cc': '5c7db4765f8b87f2666bc71c21e257a17734d2dab759a0cd983708e31097208e',
    'base/strings/string_number_conversions_internal.h': 'ee28831afd3b0563f5b5d0bffb7f3354a96b15dae169e1fbeeb236f177074037',
    'base/strings/string_util_impl_helpers.h': 'c2fdb48b59d55836c735a2007c1251df017c5e88cbd0250090e77eeb3408a2ac',
    'base/task/common/task_annotator.cc': 'bf44b4514e741fe48cd9e79f43f24b7aa09bf5c2e691122348a9a82f2f4b1862',
    'base/threading/scoped_blocking_call_internal.cc': 'd68e34b2acf1914e5b6fb040bdba22fc17b6e80319ef425036c735640c3da4a7',
    'base/process/environment_internal.cc': 'c675a99a9de0b0dc0e58fc9f66d82d114562f605634813ba195441366218daf1',
    'base/memory/platform_shared_memory_handle.h': '0b1d68d9ddb4fb5f45e2dcf65f2d8dfd6719f2f7d59560a72d1965df438acd66',
    'base/memory/platform_shared_memory_region.h': '393d93629641f88d42ad0d6b444bbdbf33379ae9c3a469357e7b5cd41427feeb',
    'base/threading/thread_local_storage.h': '1cc76c701f11524702983a8e75dc13b3d612d61c44484ec767e4d7eff562161a',
    'base/threading/thread_local_storage.cc': 'fe46907d1039701200449bef53eff25c69a268f9973d99e4b8e866440da31c5f',
    'base/message_loop/message_pump_for_ui.h': '5d7ed92b6ed0e6ccc983036abd015bbbd6810bdfaf216b0a62d6cfbf4c5269a0',
    'base/message_loop/message_pump_for_io.h': 'cab2ea5e73e0c88d5202d70359edff7983a7af86d94ad1780d34928abda0ef66',
    'base/message_loop/message_pump.cc': 'fce438071a0cd162eda5074ea76211c8c6d44994fdca9269fb8e7589dcc3ef15',
    'base/task/current_thread.h': '341f323a2c728c9e082d815b40c2f9d7e84edde74dda7ddaa432fa670be1b399',
    'base/task/current_thread.cc': '44d617d7421c8585b66c462ea09687005ba0e7692ef9aebdb7019267c9149e92',
    'base/logging/logging_settings.h': '3aad1a35a2afbd5eb008575dcbb705582d21a85fc17b2f8bef7a6a96e03ce760',
    'base/check.cc': 'cead9bd6bad693693d767b42c9f144f369ee2af7ab064f9e5c9a010f76f627eb',
    'base/scoped_clear_last_error.h': '82b51b1001fe585c64a558c285307a071830f376bb89a633e73f64879f6d557d',
    'base/logging.cc': 'f8af905b1e6e07532f5ab45f037bec61a323dc77bbc8e5e1d222514371ee3013',
    'base/synchronization/waitable_event.h': '3cd281fe0a9a7d9d7865c974d8e6d2ca0e9c7ec27aa319d6ec7f2644b1011786',
    'base/synchronization/waitable_event.cc': '519fe044e87ed743f523f600bb82e5f1c2eef0d62ab6059a049520604579b880',
    'base/time/time.h': '3d856f595a15876885d1309e6831fd60e49e66cd2fbd583f1c6ddaac8bce72bf',
    'base/files/file_path.cc': '3543354e60c0618b5ceca6316b9d180e0c0342f940d8e9664f9d44f852f87e12',
    'base/environment.h': '24138d1be0637b3764d6ca36b0f5f03a1efddd55cd03fac66c90670ea8803f9d',
    'base/environment.cc': '4e2a46b4882a7eabbc791f6dda0130d6b5e6c068524e78e85d5b08662165a4d5',
    'base/files/platform_file.h': 'f3a069e7e394ff2cd6888e031c886823749456dcb81ee74035f72ddbc8b2d64f',
    'base/files/scoped_file.h': '4df827293317e03713e7350adf0dcefa19d38de24e21654a7f8ad22cf4528a9b',
    'base/files/scoped_file.cc': '40a8ce3f07aa4a8b1b2cf4f54b925766a0bbe13ec2ea0066368550ef7b06775b',
    'base/files/file.cc': 'c8f0f4a41efcd427c62d60c7a525d12d82582eb3c30e602bcc35d074b0de0283',
    'base/debug/task_trace.cc': '64b9cfcd66286c149d6c8be0cea1e0d61324311e1eb642d06948383078b98be0',
    'base/BUILD.gn': '0b2bf323531fe088b21c5f30d808d4637e2e9bb20787216d2b7d3176c8773994',
    'base/process/process_handle.h': '1f1b60073b3e6bbb8ae61adb11cdb2c06fd596f017878c0db062131efd43cb04',
    'base/process/process_handle.cc': '3906c5157d4fb97f7580ab1f1516a003a68bd820d1b4ac58c5e41ff6d77d8fb4',
    'base/threading/platform_thread_ref.h': '192874921e6a8bae9eaf8f3366df78edbf6f6f118ca6fd11553a7d4dd6fa6856',
    'base/threading/platform_thread.h': '971058048523875f592ea44c26beafbf91a1eec0a716f60be40fee3325833092',
    'base/synchronization/lock.h': '6e31288f216b837400847b1ce217dcd8088e97033234ca590bb5615f84b08ac2',
    'base/synchronization/lock_impl.h': 'e139551d67a0e02ba6bd739849b7b3141de01700f3ab9d3b428e739456711758',
    'base/strings/string_util.h': '99c7863b952f941cf98f60d6e93d9ea671000ff70b1b4f63fe86c9eb7e156122',
    'base/strings/string_util_posix.h': 'efb87b972f035030aab5d42b9dea120d88b7649c24726df80ce0bb60a5f4c9ac',
    'base/command_line.h': '973770ed8317caccc46dd194a5f705c0721a8b6a5fbc31149cc44ab7dc94645d',
    'base/command_line.cc': '05eb1d1afc5f24dfb1d3c2ee0f709a39f37643f86dd7a9cac3ff2a8d7699bb53',
    'base/files/file_path.h': 'c8e135db3b184e838d5e7413796d8f5f32aef492ca16e347da0e100783526b0c',
    'third_party/perfetto/src/tracing/core/shared_memory_abi.cc': '3a8ae2e14f8c7c9822b86cdd0b0a570d90187be2dacbcd457e3ce1e703fec258',
    'third_party/perfetto/src/tracing/console_interceptor.cc': 'c2b498443ee4517b8920204418ff0c5e96ec65dccc467b0e68b35b92523fc933',
    'base/logging/rust_logger/lib.rs': '031a4fa7b581969225e57815d577563eec8405fac48759444134c4f214525473',
    'base/logging/rust_logger/BUILD.gn': '5eabbef9a199f97ddada03efbf80eaba0565fe793c426a2aa5c10311e5b3be1f',
    'third_party/zlib/BUILD.gn': 'ca39854b5338812359318fae7524ed6efd7da9537cae0e66f8d407f5d3c92815',
    'third_party/perfetto/include/perfetto/base/proc_utils.h': 'a6bf8a3abfe2ef502c5cdd091ba67755d0adbae7e38c955150bf024ccc186626',
    'third_party/perfetto/src/base/clock_snapshots.cc': 'd83f631879ddf0671197963a09cfb9f068d48a310da842c62b72fc2777db758f',
    'third_party/perfetto/gn/perfetto.gni': 'fdf2c3a422206ae2dc20d8d08c20c6344cf719a96642d6a24f7ca441560321c9',
    'third_party/rust/log/v0_4/BUILD.gn': '5a8d0d9c09965fdc12d83af7bb4a45cb6ce72c24fd45651d208568bf4a04e1cd',
    'third_party/rust/chromium_crates_io/vendor/log-v0_4/src/lib.rs': 'f6633a72e77e5039ef767189116986ba12a57e43304b40eebb466959e03b9a92',
    'third_party/rust/cxx/v1/BUILD.gn': 'f8ad2dffb860b94111026a04d255cbbe3e0f86a4f12f8e1b5816923cba18985d',
    'third_party/rust/chromium_crates_io/vendor/cxx-v1/src/lib.rs': '689ed1c3482c683680ec644fc760601efaa944b78b703c26eafac30f646f63f1',
    'third_party/rust/serde_json_lenient/v0_2/BUILD.gn': 'b620aafb25480fc69405ceeb40668333f8c3611d98146b686200a1fe4aaa20ea',
    'third_party/rust/chromium_crates_io/vendor/serde_json_lenient-v0_2/src/lib.rs': '59323bf9fa9046e654104b6080f1e3622f8c7f2ead27813e1ac2bed4202aea9d',
    'third_party/boringssl/BUILD.gn': '63efa6ff4bc649e7b4cf161a72ac747719ff697a6ae933742efb82cbc06bc3f5',
    'third_party/boringssl/src/crypto/internal.h': '54cd27bea4b886a6844d5df6964eece3cd0c965201df965fd9850b89940ae1bf',
    'third_party/boringssl/src/crypto/rand/internal.h': '4bd3f23a37f25a5c6db6314f62b84fe61070ac614c66acb3efd77ca4b2322cda',
    'third_party/boringssl/src/ssl/ssl_lib.cc': '03aecd510a995c8e1f7557a9dc44b05f4a48f21f3cf210da19f140800cbb856c',
    'third_party/rust/chromium_crates_io/vendor/serde_core-v1/src/crate_root.rs': '0fa71194671383f30941480cd7de9b1d008ace0d05c3d1cf3c317ed5c9639f40',
    'third_party/rust/chromium_crates_io/vendor/serde-v1/src/core/crate_root.rs': '0fa71194671383f30941480cd7de9b1d008ace0d05c3d1cf3c317ed5c9639f40',
    'third_party/rust/serde_core/v1/BUILD.gn': '132bdf871494a41231173f20e582b35e5533e2a0f70c7e06c1c0e18bda2cd5b3',
    'third_party/rust/serde/v1/BUILD.gn': '2ab9bdc976b4b26a285462846bfd047037fe89ef4be519ce343dfe57186eb0b8',
    'third_party/rust/foldhash/v0_2/BUILD.gn': 'b21b557e7df96fb668a9327c53db2a45178792143cedac5d827cad7e1452ec24',
    'third_party/rust/memchr/v2/BUILD.gn': 'be74b1b18659b8fed358eea3939b58d08bfa606c8cfac43d15f7c94f9303cfb2',
    'third_party/rust/chromium_crates_io/vendor/foldhash-v0_2/src/lib.rs': '777319e7f2919bede856e13594169cfc4bdbaf2e541463da58c86e7e832dc45f',
    'third_party/rust/chromium_crates_io/vendor/memchr-v2/src/lib.rs': '614f778a41e88a29ea0ceb8e92c839dbb6b5a61c967f8bfd962975e18f932c71',
    'build/rust/chromium_prelude/chromium_prelude.rs': '602f75cfa69277bfa5fb24fd55ce18e17f6912a6b03af615d1b0dff73a8bab86',
    'base/logging/BUILD.gn': '46404ae6aaf11d348966b0f35473c4c72d77a9c20b2a23eeb2cb04ea0810258a',
    'base/logging.h': '85360d4e33f2645ed9c3b4e0a3302aec06f538631c42514e3ccd704fcfc1461f',
    'third_party/rust/chromium_crates_io/vendor/serde_core-v1/src/lib.rs': '67cb60b55dbb2b4ecdb813c871d7f89e675ff255641445f60d33d354a054f704',
    'third_party/rust/chromium_crates_io/vendor/serde-v1/src/lib.rs': '3ebe097aa377f547eb336e44a7a999718726b32804c98c81c9f124cfc796cf7c',
    'tools/protoc_wrapper/protoc-gen-ts_proto.py': '5c47d11dd1d162e0e4b2f1c2e9ffee92d01692467379c763f6bb340c01d557c1',
    'base/allocator/partition_allocator/src/partition_alloc/stack/stack.cc': 'e046a5e98d65df593b829ab4b1541f9732c6aa55e6934f70041f9227207526a4',
    'build_overrides/partition_alloc.gni': 'eda28a6578ab3ac16cc9806198ef935e69c50cd8fca27f29a19217549b181709',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/time/time.h': '98d6bf634c5fdaf6505c48df393dbe432939660f92e359286288f2d6cf450449',
    'base/allocator/partition_allocator/src/partition_alloc/address_space_randomization.h': 'e188fdb4cdb50f4e79d035d4e6312f52fe756a4c8b3b1a1ed02abb30a2beafff',
    'base/allocator/partition_allocator/src/partition_alloc/page_allocator.cc': '696169437e262abe80a6fec317fb3a95c7fbff95497d0fccb200fcfd695b9d27',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_config.h': 'a92c159fa2d3917ff2709215a2b74088da2b0a738fde626a62cf100f8345b31f',
    'base/allocator/partition_allocator/src/partition_alloc/partition_tls.h': '9630c42d6deb4fe26269c37d0799e412ebad33ca5be3247e1e309d008ecc63ff',
    'base/allocator/partition_allocator/src/partition_alloc/thread_cache.cc': '93b59c06ec9e04e638720ef7a622f97253fa63417f15fa1d6f737a61720804b9',
    'base/allocator/partition_allocator/src/partition_alloc/spinning_mutex.cc': '2f670566b168d90dfb273ee0dfac94ef7c27a8670d1d38cf877f784df917f362',
    'third_party/abseil-cpp/absl/time/internal/cctz/src/time_zone_libc.cc': '498b80b48fe53f8812803873cdfddb5d3dee98a42c8b345fc47ca401de1b2bfd',
    'third_party/abseil-cpp/absl/time/internal/cctz/src/time_zone_info.cc': 'cc5e597f569b1f028e50daf143f936042600be7cfe32774953ef157cd21a4c6b',
    'third_party/protobuf/python/google/protobuf/descriptor_database.py': 'd27fb0f8d420add42231e67a2e70b02c08b0a281e3170c0370956916655fa2e7',
    'third_party/protobuf/src/google/protobuf/io/zero_copy_stream_impl.cc': 'aca7667bf07c59daeac823edbc7464550400cdcc95eeb2cc41a91319deb533b9',
    'third_party/abseil-cpp/absl/debugging/internal/elf_mem_image.h': '2b383d756add31277f5420db96474ea7944f0290fd33d6ba8482edc82be91fb2',
    'third_party/abseil-cpp/absl/debugging/failure_signal_handler.cc': '8b03e80cf92e2b66f54790f150ae2ef4ff791c18bd2129ad79191f03f9500040',
    'third_party/abseil-cpp/absl/synchronization/internal/pthread_waiter.h': 'b3ec00074fd91bcedfe3933f2e0de81f6e42f63b313bc5aee914b9cdf2f61a72',
    'third_party/abseil-cpp/absl/synchronization/mutex.cc': '4d8dbee70615d5761d5a6641436060ed3e7b1fbd8424f1565eef7009f9c0057b',
    'third_party/abseil-cpp/absl/log/internal/config.h': 'e5e06a681876c7d42d134f3d3e525313d32309bcce1f831a4705652b4ad98a52',
    'third_party/abseil-cpp/absl/base/config.h': 'd2cdcd88b00c6a64dd7a5a4bd1e0560bede511991b3126865f6bb863e7249391',
    'third_party/abseil-cpp/absl/base/internal/thread_identity.h': 'd200359ea92f63f53e7210de08d9cc53dd69769fbe8323abaff8c1a8f24e2d84',
    'third_party/abseil-cpp/absl/base/internal/spinlock_wait.cc': 'f8bb5948992bf0043e8b0a33aaf9b7e12231c28ad7790f33e7854927b5cd0188',
    'third_party/abseil-cpp/absl/base/internal/sysinfo.h': '004b91b692009ba4740f31ff5568c367d479b84637be92724a8baa72d95dec44',
    'third_party/abseil-cpp/absl/base/internal/sysinfo.cc': 'a6c067268aea7a5cf166c9ac0a6500674701f107d8a2293d7a86011ea4dee36d',
    'third_party/abseil-cpp/absl/base/internal/unscaledcycleclock_config.h': '8f779e52b7b4839ea707d447866a87f67a3aa840c91aab1499cbf88679a10814',
    'third_party/abseil-cpp/absl/base/BUILD.gn': 'f6c580632d447ed1a46ce3026e0182604381d5fe1c47d3b3a49ec8e55b04f114',
    'base/allocator/partition_allocator/src/partition_alloc/BUILD.gn': '72691b962697b3e958162707408a59bf426031159123a7c9421a7a63263446be',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/process/process_handle.h': '64ac91919d6a049f11b5ef5bb5063b0cd4a9a4fbf70794d45eb83b3a3787e49f',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/threading/platform_thread.h': '45e4fbeec450b72ea0633e63e7f17b8feaab6d73f574583d7f451915ce71b97e',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/threading/platform_thread_ref.h': 'a8a30eda1ad6fcf995ede35d5355d9b111aacd1b138814dc099fd1d53c89ea95',
    'build/rust/allocator/BUILD.gn': 'ba4af4728989a16c5080476537ee4da67e92d1ab301d53b0e811fa1c5a21e094',
    'build/rust/allocator/lib.rs': '03241a012540b8856a5de5eef365aa13cf28e0630730df3b3323ef88184e715a',
    'base/allocator/partition_allocator/src/partition_alloc/build_config.h': 'a0bc70bbb196d756c14b24d9da928301273a09dddcd84f2879cec475c5675811',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/scoped_clear_last_error.h': '6659b2ff66f9b814e6a5c3ee1f85cec4ebdc84ff313637b799210f5503ab96e4',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/log_message.h': '1152b52ddf3a7b5389794fd9ed0dfdbe627750309df5ed6e6a020f8681f85633',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/logging.h': 'cc20bbf50afc0242d0ec5ed40de06b5406f4e89dd4d5153060817876a3dfc9f6',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/check.cc': 'ae2037acbc14537fd893ebc7d8ea912c05aa2edf835844fb115c12c73a561b4c',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/log_message.cc': 'a2f26258b13278e238c8b2169fddf172fdd3655851f09f927f325b25531d6295',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/logging.cc': '21b5cd6712598a793198701d3d3cb475d98165fd88be4e12a5c6afefac820952',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/strings/safe_sprintf.h': '3b0bf924cfc2fcf2b30c928af0369a5f58f8919b8a33cced87276bdbd4c06c8e',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/strings/cstring_builder.cc': '4be8043d3702f4dfaa82b2c94ffb94fe93fa485afbf5898bea91a95e24ce2e66',
    'third_party/perfetto/src/base/utils.cc': 'f9d4a8b518bb0c5b78f8b0426791c7767a1bf856f17dedd0d57401327ec4e34a',
    'third_party/perfetto/src/base/time.cc': 'e0f427cb33997802685f58b813c2648cbd70ac009c7fcd21f81d8841ed37d0c6',
    'third_party/perfetto/src/base/lock_free_task_runner.cc': 'ee41b877884001efc183f9d821f6daa67bdde52bd1f178520be38d3cea6e8686',
    'third_party/perfetto/include/perfetto/ext/base/lock_free_task_runner.h': '0a4af2aaadcaeb2b4fee8a296f7657e528e77e96da6b6360b7484c8fd5f63574',
    'third_party/perfetto/src/base/unix_task_runner.cc': 'ad0b123c4ce28bc8d8ddf078247359158bad89e903f298a2a1fd9e23f54ab066',
    'third_party/perfetto/include/perfetto/ext/base/unix_task_runner.h': '2d6cd9c3a58702245af50403f431bb4450eeb5303c8679b154ab009f4ae89cab',
    'third_party/perfetto/src/base/file_utils.cc': 'ed52e1b02be69f57b0ed098fe8a294fb4b4798ab79f6962c267ac83a3ecdedc7',
    'third_party/perfetto/src/base/pipe.cc': '483438cf41402586b90f6940a696a84724276c4e8846a271d85eb8457332ca13',
    'third_party/perfetto/include/perfetto/ext/base/event_fd.h': '8f54d6aaf7af97af9a2cd738e543bfa34b956d6dda6fad619fef5dcd4d17e614',
    'third_party/perfetto/src/base/atomic_file.cc': 'd9016fb57418694f5c717e4aab93deabb8388bdb19de57ed75f685a3e0dff9ae',
    'third_party/perfetto/src/base/progress_reporter.cc': '4d46c39fd43736f95200c86ac8f707d9f16e718c34e57f081d33eff00ea668eb',
    'third_party/perfetto/include/perfetto/ext/base/paged_memory.h': '7aa47838b604cd6f8fdd1417d8412718535d9226a07183c95097dd23c2d9b77c',
    'third_party/perfetto/include/perfetto/base/time.h': 'c0c1498a52e97f557b5bc27b0d60c2c4d51aee621fdac16a41ff940a295cf8ee',
    'third_party/perfetto/include/perfetto/base/thread_utils.h': 'a2a30174d7abacbb8c2a8fc179982b6af2e66609ddbff7ebf550a587f72fced7',
    'third_party/perfetto/include/perfetto/ext/base/thread_checker.h': 'c8664a4a3d9ca94a5e740ecb7c388049647edb66d181bbb1fa324c9423af3a77',
    'third_party/perfetto/src/base/thread_checker.cc': '9a550bb7d2b5b89fc5e6e031f952222077c6ae4bb513ff75c278905464853e35',
    'build/config/gtos/BUILD.gn': 'aacb5f51f70ea5938d172639d7c360f9817ab4799c1d6a42b56cadc9bbf6d0a5',
    'third_party/perfetto/include/perfetto/base/build_config.h': '01c8b46ffc3aeb50287c3821249ba6c3ce662f0fe1a2f17958e28cac33bfc62c',
    'third_party/perfetto/src/base/BUILD.gn': '718b055ac9e786276fb6263b76f761b7dc2a6e133199040e97f2f6ea00fb06f1',
    'third_party/devtools-frontend/src/scripts/build/esbuild.js': '52d417868256adbe0f95558d591b641f0d07e34e162d01451ae6dbaf84542a8f',
    'third_party/node/check_version.py': '9a50867752c5ffcaf6c3b7a3fce6d0a704dd87b78fe3283da4185fe674902f3f',
    'build/toolchain/gtos/BUILD.gn': '167bac3e52fb475a55050346979c08b1619f06053942ec984653e4e57a05800b',
    'build/config/clang/BUILD.gn': 'e30467f05002af51f125dfe764294844228ceef5adc3454e261256f803120289',
    'third_party/dawn/src/utils/platform.h': '28c73c24cc45e33b52aedba8deb9be6743be61237feedfdcdffe97fea664f28c',
    'third_party/dawn/src/dawn/common/BUILD.gn': '5ddfe58be80ec142acdcfc5a0b2828a95b6d8562b23aaf798dabd4cc20eeb968',
    'third_party/dawn/src/dawn/common/DynamicLib.h': '9f2cc9ee99bcf18a2f4d5b6541f825f72fb9d270a3d179ac6cabd7b24d7dfae1',
    'third_party/dawn/src/dawn/common/DynamicLib.cpp': '6405a92700b8b4fd6cb97a9deb8a7b8e953a5f1af4336cb5e0a2269977066315',
    'third_party/dawn/src/dawn/common/SystemUtils.cpp': '7574fcea83b3521c1d2ae789cae47952925bfcf77417ab3de5f7cdf874c6f2c7',
    'third_party/dawn/src/dawn/common/SystemHandle.h': '6ec71a7796ebedeedf69d9b51828162a4cb014882068ab473473cc0feab08985',
    'third_party/dawn/src/dawn/common/SystemHandle.cpp': '36a1dfbe024309acdfd0311b46f60b6ff1c8b4254b1777158315a48084fa9774',
    'ui/menus/BUILD.gn': '4085f2e495bb1e385918a2e01b652b30651a550e6af4fe3d9d957ba3f30bb472',
    'ui/base/unowned_user_data/BUILD.gn': '4b68d447db5ca38c6220c30533d6b1db547a6cd43b0fb50cf971f5dbea389895',
    'third_party/nasm/nasm_assemble.gni': 'f19475e0317263e15b6c028732f2638d1e024046931fdb55434ec73f7e73992d',
    'tools/grit/grit_args.gni': 'e3e7b4cf51aea6caa044d59ddacf6b164c56eefe279e637e0712aa9fec318900',
    'tools/grit/grit/node/base.py': '7aa20d2fe8e428d1a29cf47db321a157771a173f2f92ff6c09d44c2968157f59',
    '.gn': '4a0276377f72c90c6a77bad46e6badf7b4e1a123f87adccd8bc6e61d05f70ecd',
    'build/config/rust.gni': 'a9751813e83b350f8d4ffafc595bcb7b8170ee6696fec4ed2155790dde167fce',
    'build/config/compiler/BUILD.gn': '5fd8410dce79947067a656feb24d150bb838269f3f934f3028b00a62fc56b859',
    'build/rust/gni_impl/BUILD.gn': '1106bd62a03288e3220820b1f79bbeee19eee062d5e1c34bb5fa604df1a3c6a9',
    'build/rust/gni_impl/rustc_print_cfg.py': '1a08afbd6405fa3a5a01abf7f52472f1cfc481b4908eeee872ed11f9ee1df102',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/sys/alloc/mod.rs': '605fba85756be94fdc13f40823daa82ec29b493c102564fbe36a34a3414314e1',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/sys/io/error/mod.rs': '51d30b4298f3bdba90b02936a7b4bc9891266fe8248675fe300222e24ae915e6',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/sys/thread_local/mod.rs': 'b8e407313093a89008fd0fbdd4805f2da8c7bb7711f0d36c03d858d6f0de5e4a',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/sys/random/mod.rs': 'fcd278c7ca27edd3846098bb362423da1f013da49933159e66d0f77fd68cc540',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/sys/sync/futex/mod.rs': '8edeb158d1fa1e7e9a786309684f323275e2c13b22fe974345378809012fe0cc',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/sys/sync/mutex/mod.rs': 'a58c3f5605de2ec78f6b621fa1138042cc40088cf43e21694ab08129b47b1470',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/sys/sync/condvar/mod.rs': '4738e89e6ae37d1843dbf66e3ebbf51f74b375e8199af8965288aff3255f41ca',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/sys/sync/once/mod.rs': '03fa76d79a5c65651bd627ffb2ec41f00afaccd9e0f81a48fa76201e192ce670',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/sys/sync/rwlock/mod.rs': '800959dcab669de71206b5492b81deb2765a183d323e2807daefee35fa00ae19',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/test/src/lib.rs': '3e2037f170b3e23813b9a24de1f2826d8cf01aa3c9c65c41d67cfadee4adb8f6',
    'build/rust/std/rules/BUILD.gn': 'aec704ffc0528f5c10b237fc531bf6bf6bbdc848b91beb84de2a03273ee6f795',
    'build/rust/std/BUILD.gn.hbs': 'ab89582c8238efdfc0d974e6bfbd61e384e3a3e3e7a5b4ca3376aeba0aeade05',
    'build/rust/std/gnrt_config.toml': 'caf9a486faf41fe422c774d155b31707ac2300a78fc823b0ae30e942fe73b0e3',
}

ADDITIONS = {
    'skia/ext/gtos_discardable_pixels.h': 'skia/gtos_discardable_pixels.h',
    'chrome/browser/first_run/first_run_internal_gtos.cc': 'chrome/first_run_internal_gtos.cc',
    'chrome/browser/ui/views/frame/browser_desktop_window_tree_host_gtos.cc': 'chrome/browser_desktop_window_tree_host_gtos.cc',
    'chrome/browser/process_singleton_gtos.cc': 'chrome/process_singleton_gtos.cc',
    'chrome/browser/web_applications/os_integration/web_app_os_integration_gtos.cc': 'chrome/web_app_os_integration_gtos.cc',
    'chrome/browser/shell_integration_gtos.cc': 'browser/shell_integration_gtos.cc',
    'chrome/common/chrome_paths_gtos.cc': 'browser/chrome_paths_gtos.cc',
    'content/shell/browser/shell_platform_delegate_gtos.cc': 'browser/shell_platform_delegate_gtos.cc',
    'build/config/gtos/runtime/platform_file.cpp': '../../native_v8_integration/overlay/tools/gtos_isolate_diagnostic/native-c-file/platform_file.cpp',
    'base/sync_socket_gtos.cc': 'base/sync_socket_gtos.cc',
    'gpu/config/gpu_info_collector_gtos.cc': 'ui/gpu_info_collector_gtos.cc',
    'third_party/angle/src/common/system_utils_gtos.cpp': 'ui/angle_system_utils_gtos.cpp',
    'ui/views/controls/menu/menu_config_gtos.cc': 'ui/menu_config_gtos.cc',
    'ui/shell_dialogs/select_file_dialog_gtos.cc': 'ui/select_file_dialog_gtos.cc',
    'content/renderer/renderer_main_platform_delegate_gtos.cc': 'content/renderer_main_platform_delegate_gtos.cc',
    'build/config/gtos/include/gtos/diagnostic.h': 'sdk/diagnostic.h',
    'build/config/gtos/runtime/perror_gtos.cc': 'runtime/perror_gtos.cc',
    'build/config/gtos/runtime/wide_string_gtos.cc': 'runtime/wide_string_gtos.cc',
    'third_party/pdfium/core/fxcrt/pdf_wide_stdio_gtos.cc': 'runtime/pdf_wide_stdio_gtos.cc',
    'net/base/platform_mime_util_gtos.cc': 'net/platform_mime_util_gtos.cc',
    'net/dns/address_sorter_gtos.cc': 'net/address_sorter_gtos.cc',
    'net/dns/dns_config_service_gtos.cc': 'net/dns_config_service_gtos.cc',
    'third_party/libxslt/gtos/config.h': 'xslt/config.h',
    'v8/tools/gtos_isolate_diagnostic/runtime/gtos-thread.cc': '../../native_v8_integration/overlay/tools/gtos_isolate_diagnostic/runtime/gtos-thread.cc',
    'v8/tools/gtos_isolate_diagnostic/runtime/condition-variable-core.cc': '../../native_v8_integration/overlay/tools/gtos_isolate_diagnostic/runtime/condition-variable-core.cc',
    'v8/tools/gtos_isolate_diagnostic/runtime/emutls.cc': '../../native_v8_integration/overlay/tools/gtos_isolate_diagnostic/runtime/emutls.cc',
    'v8/tools/gtos_isolate_diagnostic/runtime/thread-exit.h': '../../native_v8_integration/overlay/tools/gtos_isolate_diagnostic/runtime/thread-exit.h',
    'third_party/abseil-cpp/absl/base/internal/gtos-low-level-pages.cc': '../../native_v8_integration/overlay/third_party/abseil-cpp/absl/base/internal/gtos-low-level-pages.cc',
    'third_party/abseil-cpp/absl/base/internal/gtos-low-level-pages.h': '../../native_v8_integration/overlay/third_party/abseil-cpp/absl/base/internal/gtos-low-level-pages.h',
    'build/rust/crubit/gtos-generated.rsp': 'rust/gtos-generated.rsp',
    'third_party/sqlite/vfs_gtos.cc': 'sqlite/vfs_gtos.cc',
    'base/rand_util_gtos.cc': 'base/rand_util_gtos.cc',
    'tools/gtos_native_sdk/file-output.hpp': 'sdk/native-file-output.hpp',
    'tools/gtos_native_sdk/file-output.cc': 'sdk/native-file-output.cc',
    'tools/gtos_native_sdk/file-input.hpp': 'sdk/native-file-input.hpp',
    'tools/gtos_native_sdk/file-input.cc': 'sdk/native-file-input.cc',
    'third_party/swiftshader/src/System/GtosTextOutput.hpp': 'sdk/swiftshader-text-output.hpp',
    'build/config/gtos/include/sched.h': 'sdk/sched.h',
    'build/config/gtos/include/alloca.h': 'sdk/alloca.h',
    'third_party/cpuinfo/src/src/x86/gtos/init.c': 'sdk/cpuinfo-init.c',
    'build/config/gtos/runtime/file_internal.h': '../../native_libxml_file/file_internal.h',
    'build/config/gtos/runtime/directory.cpp': '../../native_libxml_file/directory.cpp',
    'build/config/gtos/runtime/exit_gtos.cc': 'runtime/exit_gtos.cc',
    'build/config/gtos/runtime/fnmatch_gtos.cc': 'runtime/fnmatch_gtos.cc',
    'build/config/gtos/runtime/putc_gtos.cc': 'runtime/putc_gtos.cc',
    'build/config/gtos/runtime/time_gtos.cc': 'runtime/time_gtos.cc',
    'build/config/gtos/include/fnmatch.h': 'sdk/fnmatch.h',
    'build/config/gtos/include/llvm-libc-macros/fnmatch-macros.h': '//third_party/llvm-libc/src/include/llvm-libc-macros/fnmatch-macros.h',
    'third_party/dav1d/config/gtos/x86/config.h': 'dav1d/config.h',
    'third_party/dav1d/config/gtos/x86/config.asm': 'dav1d/config.asm',
    'build/config/gtos/runtime/ffmpeg/clock.cc': 'sdk/ffmpeg/clock.cc',
    'build/config/gtos/runtime/ffmpeg/libc_sources.gni': 'sdk/ffmpeg/libc_sources.gni',
    'third_party/ffmpeg/chromium/config/Chromium/gtos/ia32/config.h': 'ffmpeg/config.h',
    'third_party/ffmpeg/chromium/config/Chromium/gtos/ia32/config_components.h': 'ffmpeg/config_components.h',
    'third_party/ffmpeg/chromium/config/Chromium/gtos/ia32/libavutil/avconfig.h': 'ffmpeg/libavutil/avconfig.h',
    'third_party/ffmpeg/chromium/config/Chromium/gtos/ia32/libavutil/ffversion.h': 'ffmpeg/libavutil/ffversion.h',
    'third_party/ffmpeg/chromium/config/Chromium/gtos/ia32/libavformat/demuxer_list.c': 'ffmpeg/libavformat/demuxer_list.c',
    'third_party/ffmpeg/chromium/config/Chromium/gtos/ia32/libavformat/muxer_list.c': 'ffmpeg/libavformat/muxer_list.c',
    'third_party/ffmpeg/chromium/config/Chromium/gtos/ia32/libavformat/protocol_list.c': 'ffmpeg/libavformat/protocol_list.c',
    'third_party/ffmpeg/chromium/config/Chromium/gtos/ia32/libavcodec/parser_list.c': 'ffmpeg/libavcodec/parser_list.c',
    'third_party/ffmpeg/chromium/config/Chromium/gtos/ia32/libavcodec/codec_list.c': 'ffmpeg/libavcodec/codec_list.c',
    'third_party/ffmpeg/chromium/config/Chromium/gtos/ia32/libavcodec/bsf_list.c': 'ffmpeg/libavcodec/bsf_list.c',
    'third_party/ffmpeg/chromium/config/Chromium/gtos/ia32/sources.gni': 'ffmpeg/sources.gni',
    'build/config/gtos/runtime/ffmpeg/pthread.h': 'sdk/ffmpeg/pthread.h',
    'build/config/gtos/runtime/ffmpeg/pthread.cc': 'sdk/ffmpeg/pthread.cc',
    'build/config/gtos/runtime/ffmpeg/errno.h': 'sdk/ffmpeg/errno.h',
    'build/config/gtos/runtime/ffmpeg/math.h': 'sdk/ffmpeg/math.h',
    'build/config/gtos/runtime/ffmpeg/hyperbolic.cc': 'sdk/ffmpeg/hyperbolic.cc',
    'build/config/gtos/runtime/posix_file.cpp': '../../native_libxml_file/posix_file.cpp',
    'third_party/rust/sfv/v0_15/wrapper/lib_gtos.rs': 'rust/sfv-wrapper-gtos.rs',
    'third_party/snappy/gtos/config.h': 'snappy/config.h',
    'content/common/font_list_gtos.cc': 'content/font_list_gtos.cc',
    'content/browser/child_process_launcher_helper_gtos.cc': 'content/child_process_launcher_helper_gtos.cc',
    'mojo/core/channel_gtos.cc': 'mojo/channel_gtos.cc',
    'net/socket/tcp_socket_gtos.cc': 'net/tcp_socket_gtos.cc',
    'net/socket/tcp_socket_gtos.h': 'net/tcp_socket_gtos.h',
    'net/socket/udp_socket_gtos.h': 'net/udp_socket_gtos.h',
    'build/config/gtos/include/llvm-libc-types/size_t.h': '//third_party/llvm-libc/src/include/llvm-libc-types/size_t.h',
    'build/config/gtos/include/llvm-libc-types/struct_iovec.h': '//third_party/llvm-libc/src/include/llvm-libc-types/struct_iovec.h',
    'build/config/gtos/runtime/address_text.cc': 'runtime/address_text.cc',
    'build/config/gtos/include/arpa/inet.h': 'sdk/arpa/inet.h',
    'base/files/gtos_file_snapshot.h': 'base/gtos_file_snapshot.h',
    'tools/gtos_native_sdk/native-thread.h': 'sdk/native-thread.h',
    'tools/gtos_native_sdk/native-thread.cc': 'sdk/native-thread.cc',
    'build/config/gtos/include/llvm-libc-types/struct_addrinfo.h': '../../native_v8_integration/sdk/llvm-libc-types/struct_addrinfo.h',
    'third_party/webrtc/rtc_base/net_helpers_gtos.cc': 'webrtc/net_helpers_gtos.cc',
    'build/config/gtos/include/math.h': 'sdk/math.h',
    'build/config/gtos/runtime/tanh.cc': 'sdk/tanh.cc',
    'build/config/gtos/include/memory.h': 'sdk/memory.h',
    'third_party/libaom/source/config/gtos/generic/config/aom_config.c': 'libaom/aom_config.c',
    'third_party/libaom/source/config/gtos/generic/config/aom_config.h': 'libaom/aom_config.h',
    'third_party/libaom/source/config/gtos/generic/config/aom_dsp_rtcd.h': '//third_party/libaom/source/config/linux/generic/config/aom_dsp_rtcd.h',
    'third_party/libaom/source/config/gtos/generic/config/aom_scale_rtcd.h': '//third_party/libaom/source/config/linux/generic/config/aom_scale_rtcd.h',
    'third_party/libaom/source/config/gtos/generic/config/av1_rtcd.h': '//third_party/libaom/source/config/linux/generic/config/av1_rtcd.h',
    'build/config/gtos/include/setjmp.h': 'sdk/setjmp.h',
    'build/config/gtos/include/gtos/once.h': 'sdk/once.h',
    'build/config/gtos/runtime/BUILD.gn': 'sdk/codec-runtime.gn',
    'build/config/gtos/runtime/assert.cc': 'runtime/assert.cc',
    'build/config/gtos/runtime/codec_once.cc': 'sdk/codec_once.cc',
    'third_party/libc++abi/src/src/gtos/cxa_guard.cpp': '//third_party/libc++abi/src/src/cxa_guard.cpp',
    'third_party/libc++abi/src/src/gtos/cxa_guard_impl.h': '//third_party/libc++abi/src/src/cxa_guard_impl.h',
    'build/config/gtos/runtime/setjmp_i386.S': 'sdk/setjmp_i386.S',
    'third_party/libvpx/source/config/gtos/generic/vpx_config.h': 'libvpx/vpx_config.h',
    'third_party/libvpx/source/config/gtos/generic/vpx_config.c': 'libvpx/vpx_config.c',
    'third_party/libvpx/source/config/gtos/generic/vp8_rtcd.h': '//third_party/libvpx/source/config/linux/generic/vp8_rtcd.h',
    'third_party/libvpx/source/config/gtos/generic/vp9_rtcd.h': '//third_party/libvpx/source/config/linux/generic/vp9_rtcd.h',
    'third_party/libvpx/source/config/gtos/generic/vpx_dsp_rtcd.h': '//third_party/libvpx/source/config/linux/generic/vpx_dsp_rtcd.h',
    'third_party/libvpx/source/config/gtos/generic/vpx_scale_rtcd.h': '//third_party/libvpx/source/config/linux/generic/vpx_scale_rtcd.h',
    'content/shell/app/heap_gtos.cc': 'content/heap_gtos.cc',
    'content/shell/app/entry_gtos.cc': 'content/entry_gtos.cc',
    'build/config/gtos/ozone_extra.gni': 'ozone/ozone_extra.gni',
    'ui/ozone/platform/gtos/BUILD.gn': 'ozone/BUILD.gn',
    'ui/ozone/platform/gtos/ozone_platform_gtos.cc': 'ozone/ozone_platform_gtos.cc',
    'ui/ozone/platform/gtos/surface_factory_gtos.cc': 'ozone/surface_factory_gtos.cc',
    'ui/ozone/platform/gtos/surface_factory_gtos.h': 'ozone/surface_factory_gtos.h',
    'build/config/gtos/include/process/native_window_adapter.h': '../../../include/process/native_window_adapter.h',
    'build/config/gtos/include/process/native_window_frame.h': '../../../include/process/native_window_frame.h',
    'build/config/gtos/include/process/window_abi.h': '../../../include/process/window_abi.h',
    'build/config/gtos/include/process/window_client.h': '../../../include/process/window_client.h',
    'content/shell/app/native-start.s': '../../native_v8_integration/overlay/tools/gtos_isolate_diagnostic/native-start.s',
    'content/shell/app/native.ld': '../../native_v8_integration/overlay/tools/gtos_isolate_diagnostic/native.ld',
    'build/config/gtos/include/llvm-libc-macros/stdint-macros.h': '../../native_v8_integration/sdk/llvm-libc-macros/stdint-macros.h',
    'build/config/gtos/include/llvm-libc-types/socklen_t.h': '../../native_v8_integration/sdk/llvm-libc-types/socklen_t.h',
    'build/config/gtos/include/llvm-libc-types/sa_family_t.h': '../../native_v8_integration/sdk/llvm-libc-types/sa_family_t.h',
    'build/config/gtos/include/llvm-libc-types/in_addr_t.h': '../../native_v8_integration/sdk/llvm-libc-types/in_addr_t.h',
    'build/config/gtos/include/llvm-libc-types/in_port_t.h': '../../native_v8_integration/sdk/llvm-libc-types/in_port_t.h',
    'build/config/gtos/include/llvm-libc-types/struct_sockaddr.h': '../../native_v8_integration/sdk/llvm-libc-types/struct_sockaddr.h',
    'build/config/gtos/include/llvm-libc-types/struct_in_addr.h': '../../native_v8_integration/sdk/llvm-libc-types/struct_in_addr.h',
    'build/config/gtos/include/llvm-libc-types/struct_in6_addr.h': '../../native_v8_integration/sdk/llvm-libc-types/struct_in6_addr.h',
    'build/config/gtos/include/llvm-libc-types/struct_sockaddr_in.h': '../../native_v8_integration/sdk/llvm-libc-types/struct_sockaddr_in.h',
    'build/config/gtos/include/llvm-libc-types/struct_sockaddr_in6.h': '../../native_v8_integration/sdk/llvm-libc-types/struct_sockaddr_in6.h',
    'build/config/gtos/include/llvm-libc-types/struct_sockaddr_storage.h': '../../native_v8_integration/sdk/llvm-libc-types/struct_sockaddr_storage.h',
    'build/config/gtos/include/net/address_types.h': '../../../include/net/address_types.h',
    'build/config/gtos/include/sys/socket.h': '../../../include/sys/socket.h',
    'build/config/gtos/include/netinet/in.h': '../../../include/netinet/in.h',
    'v8/src/base/debug/stack_trace_gtos.cc': '../../native_v8_integration/overlay/src/base/debug/stack_trace_gtos.cc',
    'v8/src/base/platform/platform-gtos.cc': '../../native_v8_integration/overlay/src/base/platform/platform-gtos.cc',
    'v8/src/base/platform/gtos-native-api/vm_abi.h': '../../native_v8_integration/overlay/src/base/platform/gtos-native-api/vm_abi.h',
    'v8/src/base/platform/gtos-native-api/readonly_abi.h': '../../native_v8_integration/overlay/src/base/platform/gtos-native-api/readonly_abi.h',
    'v8/src/base/platform/gtos-native-api/abi.h': '../../native_v8_integration/overlay/src/base/platform/gtos-native-api/abi.h',
    'v8/src/base/platform/gtos-native-api/clock_abi.h': '../../native_v8_integration/overlay/src/base/platform/gtos-native-api/clock_abi.h',
    'v8/src/base/platform/gtos-native-api/info_abi.h': '../../native_v8_integration/overlay/src/base/platform/gtos-native-api/info_abi.h',
    'v8/src/base/platform/gtos-native-api/realtime_abi.h': '../../native_v8_integration/overlay/src/base/platform/gtos-native-api/realtime_abi.h',
    'v8/src/base/platform/gtos-native-services.h': '../../native_v8_integration/overlay/src/base/platform/gtos-native-services.h',
    'v8/src/base/platform/gtos-clock-bridge.h': '../../native_v8_integration/overlay/src/base/platform/gtos-clock-bridge.h',
    'v8/src/base/platform/gtos-clock-bridge.cc': '../../native_v8_integration/overlay/src/base/platform/gtos-clock-bridge.cc',
    'v8/tools/gtos_isolate_diagnostic/runtime/gtos-semaphore.cc': '../../native_v8_integration/overlay/tools/gtos_isolate_diagnostic/runtime/gtos-semaphore.cc',
    'v8/tools/gtos_isolate_diagnostic/runtime/thread-context.cc': '../../native_v8_integration/overlay/tools/gtos_isolate_diagnostic/runtime/thread-context.cc',
    'v8/tools/gtos_isolate_diagnostic/runtime/thread-context.h': '../../native_v8_integration/overlay/tools/gtos_isolate_diagnostic/runtime/thread-context.h',
    'v8/tools/gtos_isolate_diagnostic/runtime/thread-core.cc': '../../native_v8_integration/overlay/tools/gtos_isolate_diagnostic/runtime/thread-core.cc',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/os/gtos.rs': 'rust/gtos_os_ffi.rs',
    'build/config/gtos/include/process/file_abi.h': '../../../include/process/file_abi.h',
    'build/config/gtos/include/process/content_launch_abi.h': '../../../include/process/content_launch_abi.h',
    'build/config/gtos/include/process/loopback_abi.h': '../../../include/process/loopback_abi.h',
    'build/config/gtos/include/process/realtime_abi.h': '../../../include/process/realtime_abi.h',
    'build/config/gtos/include/common/version.h': '../../../include/common/version.h',
    'base/files/file_gtos.cc': 'base/file_gtos.cc',
    'base/files/memory_mapped_file_gtos.cc': 'base/memory_mapped_file_gtos.cc',
    'base/native_library_gtos.cc': 'base/native_library_gtos.cc',
    'base/process/process_metrics_gtos.cc': 'base/process_metrics_gtos.cc',
    'build/config/gtos/include/process/system_memory_abi.h': '../../../include/process/system_memory_abi.h',
    'build/config/gtos/include/process/profile_space_abi.h': '../../../include/process/profile_space_abi.h',
    'base/memory/platform_shared_memory_gtos.cc': 'base/platform_shared_memory_gtos.cc',
    'build/config/gtos/include/process/shared_memory_abi.h': '../../../include/process/shared_memory_abi.h',
    'base/threading/thread_local_storage_gtos.cc': 'base/thread_local_storage_gtos.cc',
    'build/config/gtos/include/process/thread_slot_abi.h': '../../../include/process/thread_slot_abi.h',
    'build/config/gtos/include/process/clock_page_abi.h': '../../../include/process/clock_page_abi.h',
    'build/config/gtos/include/process/monotonic_clock_page.h': 'sdk/process/monotonic_clock_page.h',
    'build/config/gtos/include/process/tcp_abi.h': '../../../include/process/tcp_abi.h',
    'build/config/gtos/include/process/identity_abi.h': '../../../include/process/identity_abi.h',
    'build/config/gtos/include/process/scheduling_abi.h': '../../../include/process/scheduling_abi.h',
    'build/config/gtos/include/process/thread_abi.h': '../../../include/process/thread_abi.h',
    'base/synchronization/waitable_event_gtos.cc': 'base/waitable_event_gtos.cc',
    'base/synchronization/condition_variable_gtos.cc': 'base/condition_variable_gtos.cc',
    'base/debug/debugger_gtos.cc': 'base/debugger_gtos.cc',
    'base/files/file_util_gtos.cc': 'base/file_util_gtos.cc',
    'base/debug/stack_trace_gtos.cc': 'base/stack_trace_gtos.cc',
    'base/process/process_gtos.cc': 'base/process_gtos.cc',
    'base/time/time_now_gtos.cc': 'base/time_now_gtos.cc',
    'base/synchronization/lock_impl_gtos.cc': 'base/lock_impl_gtos.cc',
    'base/threading/platform_thread_gtos.cc': 'base/platform_thread_gtos.cc',
    'third_party/boringssl/src/crypto/thread_gtos.cc': '../../native_boringssl/overlay/third_party/boringssl/src/crypto/thread_gtos.cc',
    'third_party/boringssl/src/crypto/rand/gtos.cc': 'runtime/boringssl_entropy.cc',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/rand_util_gtos.cc': 'partition_alloc/rand_util_gtos.cc',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/time/time_now_gtos.cc': 'partition_alloc/time_now_gtos.cc',
    'base/allocator/partition_allocator/src/partition_alloc/page_allocator_internals_gtos.h': 'partition_alloc/page_allocator_internals_gtos.h',
    'third_party/abseil-cpp/absl/base/internal/spinlock_gtos.inc': 'abseil/spinlock_gtos.inc',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/process/process_handle_gtos.cc': '../../native_partition_platform/overlay/base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/process/process_handle_gtos.cc',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/threading/platform_thread_gtos.cc': '../../native_partition_platform/overlay/base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/threading/platform_thread_gtos.cc',
    'tools/gtos_native_sdk/native-services.h': '../../native_partition_platform/overlay/tools/gtos_native_sdk/native-services.h',
    'build/config/gtos/include/process/abi.h': 'sdk/process/abi.h',
    'build/config/gtos/include/process/environment_abi.h': '../../../include/process/environment_abi.h',
    'tools/gtos_native_sdk/environment/environment.cc': '../../native_environment/sdk/environment.cc',
    'tools/gtos_native_sdk/environment/environment.h': '../../native_environment/sdk/environment.h',
    'tools/gtos_native_sdk/environment/config/app.h': '../../native_environment/sdk/config/app.h',
    'tools/gtos_native_sdk/environment/config/gtos/app.h': '../../native_environment/sdk/config/gtos/app.h',
    'third_party/perfetto/include/perfetto/ext/base/native_wait.h': 'perfetto/native_wait.h',
    'third_party/perfetto/src/base/native_wait_gtos.cc': 'perfetto/native_wait_gtos.cc',
    'third_party/perfetto/src/base/event_fd_gtos.cc': 'perfetto/event_fd_gtos.cc',
    'build/config/gtos/include/process/event_abi.h': 'sdk/process/event_abi.h',
    'third_party/perfetto/src/base/system_info_gtos.cc': 'perfetto/system_info_gtos.cc',
    'build/config/gtos/include/process/info_abi.h': 'sdk/process/info_abi.h',
    'third_party/perfetto/src/base/cpu_time_gtos.cc': 'perfetto/cpu_time_gtos.cc',
    'build/config/gtos/include/process/cpu_clock_abi.h': 'sdk/process/cpu_clock_abi.h',
    'build/config/gtos/include/process/clock_abi.h': 'sdk/process/clock_abi.h',
    'third_party/perfetto/src/base/paged_memory_gtos.cc': 'perfetto/paged_memory_gtos.cc',
    'build/config/gtos/include/process/vm_abi.h': '../../../include/process/vm_abi.h',
    'build/config/gtos/include/time.h': 'sdk/time.h',
    'build/config/gtos/include/sys/time.h': 'sdk/sys/time.h',
    'build/config/gtos/include/unistd.h': 'sdk/unistd.h',
    'third_party/perfetto/src/base/ctrl_c_handler_gtos.cc': 'perfetto/ctrl_c_handler_gtos.cc',
    'third_party/perfetto/src/tracing/platform_gtos.cc': 'perfetto/platform_gtos.cc',
    'build/config/gtos/include/__external_threading': 'sdk/__external_threading',
    'build/config/gtos/include/gtos_condition_variable.h': 'sdk/gtos_condition_variable.h',
    'build/config/gtos/include/storage/content_volume_layout.h': '../../../include/storage/content_volume_layout.h',
    'tools/gtos_native_sdk/probe/BUILD.gn': 'probe/content-base-sync.gn',
    'tools/gtos_native_sdk/probe/gtos_content_asset_guest_test.cc': '../../../tests/gtos_content_asset_guest_test.cc',
    'tools/gtos_native_sdk/probe/gtos_content_base_platform_guest_test.cc': '../../../tests/gtos_content_base_platform_guest_test.cc',
    'tools/gtos_native_sdk/probe/gtos_content_condition_variable_guest_test.cc': '../../../tests/gtos_content_condition_variable_guest_test.cc',
    'tools/gtos_native_sdk/probe/gtos_content_event_watcher_guest_test.cc': '../../../tests/gtos_content_event_watcher_guest_test.cc',
    'tools/gtos_native_sdk/probe/gtos_content_ozone_guest_test.cc': '../../../tests/gtos_content_ozone_guest_test.cc',
    'tools/gtos_native_sdk/probe/gtos_content_mojo_guest_test.cc': '../../../tests/gtos_content_mojo_guest_test.cc',
    'tools/gtos_mojo_probe/BUILD.gn': 'probe/chromium-mojo.gn',
    'tools/gtos_mojo_probe/gtos_chromium_mojo_process_test.cc': '../../../tests/gtos_chromium_mojo_process_test.cc',
    'tools/gtos_mojo_probe/gtos_chromium_mojo_endpoints_test.cc': '../../../tests/gtos_chromium_mojo_endpoints_test.cc',
    'tools/gtos_native_sdk/probe/gtos_content_resources_guest_test.cc': '../../../tests/gtos_content_resources_guest_test.cc',
    'build/config/gtos/include/inttypes.h': 'sdk/inttypes.h',
    'build/config/gtos/include/llvm-libc-macros/inttypes-macros.h': 'sdk/llvm-libc-macros/inttypes-macros.h',
    'build/config/gtos/include/llvm-libc-types/imaxdiv_t.h': 'sdk/llvm-libc-types/imaxdiv_t.h',
    'build/config/gtos/include/sys/types.h': 'sdk/sys/types.h',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/sys/alloc/gtos.rs': 'rust/alloc.rs',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/sys/io/error/gtos.rs': 'rust/error.rs',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/sys/thread_local/key/gtos.rs': 'rust/tls.rs',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/sys/random/gtos.rs': 'rust/random.rs',
    'third_party/rust-toolchain/lib/rustlib/src/rust/library/std/src/sys/sync/futex/gtos.rs': 'rust/futex.rs',
}

# Patch private copies of the qualified platform sources.
PATCHED_ADDITIONS = {
    'third_party/libc++abi/src/src/gtos/cxa_guard_impl.h',
    'build/config/gtos/runtime/platform_file.cpp',
    'third_party/boringssl/src/crypto/thread_gtos.cc',
    'build/config/gtos/runtime/directory.cpp',
    'v8/tools/gtos_isolate_diagnostic/runtime/gtos-thread.cc',
    'v8/tools/gtos_isolate_diagnostic/runtime/condition-variable-core.cc',
    'v8/tools/gtos_isolate_diagnostic/runtime/emutls.cc',
    'v8/tools/gtos_isolate_diagnostic/runtime/thread-context.cc',
    'v8/tools/gtos_isolate_diagnostic/runtime/thread-core.cc',
    'v8/src/base/platform/gtos-native-services.h',
    'v8/src/base/platform/gtos-clock-bridge.cc',
    'tools/gtos_native_sdk/native-services.h',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/threading/platform_thread_gtos.cc',
    'third_party/abseil-cpp/absl/base/internal/gtos-low-level-pages.cc',
    'third_party/abseil-cpp/absl/base/internal/gtos-low-level-pages.h',
    'v8/src/base/debug/stack_trace_gtos.cc',
    'v8/src/base/platform/platform-gtos.cc',
}

# These provider bytes are pinned by the source locks or supplied SDK.
ADDITION_SHA256 = {
    'chrome/browser/shell_integration_gtos.cc': '9fc9feb9a9938f152bd96cde9851b0f4df1898f37fee415b7b3bf4663ee24e9a',
    'chrome/common/chrome_paths_gtos.cc': '3cbbe55f78885f9da96b4bffd47ffea4f274bfebd782dd4a8f1d6ae2c19d36fb',
    'third_party/libc++abi/src/src/gtos/cxa_guard.cpp': '97dbc2a48acb2233301bd7c11717cda173b23c73e7da64eb1710332c3b19f54d',
    'third_party/libc++abi/src/src/gtos/cxa_guard_impl.h': 'a797e74fdd91db19cfe8df5ce8a8a8b5ac1ecc0386fe9675476c786b40d34853',
    'build/config/gtos/runtime/platform_file.cpp': 'ea166301180799dcac8e599d167fe743820e3afb4ad1d7d7e5dc9ec9336ed86b',
    'build/config/gtos/runtime/directory.cpp': 'bdc65bf6eeb758adf8bd1d541dce9a8cd49508d9b545e40d7b6bad2a08bc7aae',
    'build/config/gtos/include/llvm-libc-macros/fnmatch-macros.h': 'beaf82fb2c84c3135286d48a40814d266456716543d7971d603e5b0d2c3b6a23',
    'third_party/libxslt/gtos/config.h': '5a00bcd7d287f424eeed0341af302d8493301700bbe8c6fed21a4ed859cbd2c0',
    'v8/tools/gtos_isolate_diagnostic/runtime/gtos-thread.cc': '2d9fc70c28f00c493ba99c685099e3f96b3a6cf0f5749c1fcaa88f82f7df1f25',
    'v8/tools/gtos_isolate_diagnostic/runtime/condition-variable-core.cc': '7512bf2745e4ff4a145539aa75b44377a2482192dd476f68509a7c62baaf08fa',
    'v8/tools/gtos_isolate_diagnostic/runtime/emutls.cc': 'b74e36a2fb1786dc618c3380bac3ba8ff2f016f7ed30cdb1dbfdcb73fc5dbf29',
    'v8/tools/gtos_isolate_diagnostic/runtime/thread-context.cc': 'f1c3fb0f57ee63e5e4182d35a0e744cfc97042aa0fac03b88c086ca08340f09f',
    'v8/tools/gtos_isolate_diagnostic/runtime/thread-core.cc': 'dc3e78e94d1c5971809749ef88c0f713ec79f717733ea0e67bd22b1e04c70879',
    'v8/src/base/platform/gtos-native-services.h': '116d34133d4b3809db535b97e28f1a413c4a07b9a09ffff02813c3665292294b',
    'v8/src/base/platform/gtos-clock-bridge.cc': '14d04b6523daa117d9bcd6d39feb64a94c5cd02724eb619b10d586e85fc04ca3',
    'v8/tools/gtos_isolate_diagnostic/runtime/thread-exit.h': '74ee5c8353f5ec509a70751e198e05886003ccbf20b736c5e584b3d99270be24',
    'third_party/abseil-cpp/absl/base/internal/gtos-low-level-pages.cc': '4971352adbf49f1ef041b06eb28710094a35415a6102a88534e401c0829ec8f9',
    'third_party/abseil-cpp/absl/base/internal/gtos-low-level-pages.h': 'bbfcc0c66da3784d6735963d343f5f947d92f85f3907f44a27b1d3823ca1bb2d',
    'v8/src/base/debug/stack_trace_gtos.cc': 'b264765845298b2406ed31cbb328b1ca94e4abd499280f4ce6e43f630302130a',
    'v8/src/base/platform/platform-gtos.cc': '4a5f12d773bfdc87994b1984d1538070aa420b652ab9ffc477c1821171fec185',
    'v8/src/base/platform/gtos-native-api/vm_abi.h': '35692ed3e81152863a97cf8aeb8a24613465a01879e76500c369cb59f6e23c11',
    'v8/src/base/platform/gtos-native-api/readonly_abi.h': '3c30d437057c17fcad09a0efc33c40d8c99cb9f008b7a133c31a65e19fffa383',
    'build/config/gtos/include/llvm-libc-types/size_t.h': '5a7a6ed640a5f29f7e63d936980d77e087c1ba60eba572f61dc59d83a71b293f',
    'build/config/gtos/include/llvm-libc-types/struct_iovec.h': '500da38e3daf069a6536b84654d3bd1d6312fde9a6ab06cb011bf0ce7f4e4c41',
    'build/config/gtos/include/llvm-libc-types/struct_addrinfo.h': '27f3b3374674919210220880f73089f4dfa0c0f5005fe757ecbe59cca06b3dfa',
    'third_party/libaom/source/config/gtos/generic/config/aom_config.c': '4652780bd3ba3c0c76f37c57ccb7c4be1a4c044e048a568774920bba47349473',
    'third_party/libaom/source/config/gtos/generic/config/aom_config.h': '32fdc8b766b308e99b914f7fae3761bfd12950c7a529b25758dc1bc64080d8da',
    'third_party/libaom/source/config/gtos/generic/config/aom_dsp_rtcd.h': 'efc25489dc85b1aca8122d9a980e85b45a1b68dcdb8a1e00c6893c96ecd73a1e',
    'third_party/libaom/source/config/gtos/generic/config/aom_scale_rtcd.h': '16c294bebc7c8e685323f7c8ad06ab20ad079e003cb0a6b18c34d1bd907e4f64',
    'third_party/libaom/source/config/gtos/generic/config/av1_rtcd.h': 'adaba557502c501f52c7efc030cec6ee1e34e0a00690ffe34e85e75e86b0a32f',
    'third_party/libvpx/source/config/gtos/generic/vpx_config.h': '13a4c6c78c53def6ba2892e098d8854b9e20afefe916bad503a3e1cae33d9ec4',
    'third_party/libvpx/source/config/gtos/generic/vpx_config.c': 'a36950eaf7075cd62a7fe015dcb66b005bd422fd9f7dbeca0b0c245f39f4d1a5',
    'third_party/libvpx/source/config/gtos/generic/vp8_rtcd.h': '6b883c287ccef9dea38ec4e6965ab0c60068fbbaac0ad5c853ed7d1c92ac1092',
    'third_party/libvpx/source/config/gtos/generic/vp9_rtcd.h': '0c63b0563777861be50eaf0ae9e2a30e64dadba5fe6cfb2b23792467b4643e73',
    'third_party/libvpx/source/config/gtos/generic/vpx_dsp_rtcd.h': '022ac54cbd13c2bf3db86bffb80ce6611f36500da3942a4bffaafcdc6a4a58d7',
    'third_party/libvpx/source/config/gtos/generic/vpx_scale_rtcd.h': '5bd74357a41aea413e4b7f84b695eb3af094d794c112bcfbd614e505148d2a5f',
    'content/shell/app/native-start.s': '7f56a50ec84155e45d8e5a3ef4531b7c3de426b308a89eed599d5d1e8fd5e98f',
    'content/shell/app/native.ld': '6364feb8b9a5182a61014d73196d4be28b62a5e17dfaac5f494a935ce2da5eca',
    'build/config/gtos/include/llvm-libc-macros/stdint-macros.h': '2de52e163a2bf0251a5ebde3777dfa7b4cc39a3baa94b9830f4bef81b7a53f77',
    'build/config/gtos/include/llvm-libc-types/socklen_t.h': 'b690e8848e4ef3bcd8e1428adee44014b33eac47992f07d22d62f7dd3eb5c162',
    'build/config/gtos/include/llvm-libc-types/sa_family_t.h': 'e4af7bd87fd16b03bb98c80da78efe99660ff937867594e54b883797d5911ecf',
    'build/config/gtos/include/llvm-libc-types/in_addr_t.h': '7e80c984d352ef90ffb49564b9a2a77393ee13591f96273ecd3f7c7e6fffc77a',
    'build/config/gtos/include/llvm-libc-types/in_port_t.h': 'fce4063553570a77c0f99dae2baada9128e975a2284248ed7bdaf655a6b3e5ee',
    'build/config/gtos/include/llvm-libc-types/struct_sockaddr.h': '0c4099661ac5943b18eef5b75f12264c5c7cd04d37262aa3e4a5d5484d5a779e',
    'build/config/gtos/include/llvm-libc-types/struct_in_addr.h': 'ceffd28e45fef6d3ae5eeb5eb49eb0a56a9980f27d5702d214d04d1aaa442a22',
    'build/config/gtos/include/llvm-libc-types/struct_in6_addr.h': '0ebc3ed093ee5bb490f92d4df694f7e12e7807d57aa3cd58893618178bb04a53',
    'build/config/gtos/include/llvm-libc-types/struct_sockaddr_in.h': '965edf357542ea39f0885692038c2da4a308c99a7bd5cf977c385a0d62bf8cda',
    'build/config/gtos/include/llvm-libc-types/struct_sockaddr_in6.h': '5377a9cbe49b2ad82b38b816ead821d5f68a3208acdf39bd650db70f59fddfea',
    'build/config/gtos/include/llvm-libc-types/struct_sockaddr_storage.h': '053f8bd884efecfbc555e21e9d1fb75b0a7bf8b6ea384c446da04ece5e6f3558',
    'third_party/boringssl/src/crypto/thread_gtos.cc': '38b3827787f1c29d32b072c1e64fb59c8f16e19397367231276a7ceddcb14099',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/process/process_handle_gtos.cc': '4b3a71a0ea7dd3f1c3215b889a0e727633a72db70bb553febe61a05c34dd7743',
    'base/allocator/partition_allocator/src/partition_alloc/partition_alloc_base/threading/platform_thread_gtos.cc': '24e11c6c201c1e81362da557ca2184f0ec3ae4f81479ba7ad497e351460c1cda',
    'tools/gtos_native_sdk/native-services.h': '2f3c8b2b534cedc98287141b98c74567917b4d57814c49f6672e914689ded6b8',
}

# Python resolves a symlinked entry script before populating sys.path[0]. Keep
# the unchanged TypeScript entry inside the private checkout so its validators
# and GN arguments agree on the source root. No dependency check is relaxed.
MATERIALIZED = {
    # Use the upstream error classes and errno messages in the target runtime.
    'third_party/libc++/src/src/error_category.cpp': '06dff42f4f4dbb2d143b5e677f8bec24cc33bfd3f828562d53765f088a3e5fad',
    'third_party/libc++/src/src/include/atomic_support.h': 'c01d71b5a8fe48773f3670166030284b1050413e22f24bf21bb8c64637036f9e',
    'third_party/libc++/src/src/include/config_elast.h': '5954265d6afa068330beadd159eaa6a4821398a8c20fa4c3ae7886fe5e9cc155',
    'third_party/libc++/src/src/include/refstring.h': '8051168ed2c4e4fd0ecb921ad90b15422b62f0c66678c11f9acf90940736f8d4',
    'third_party/libc++/src/src/stdexcept.cpp': 'af6a2e2aea77ebf269f858d1056e50aff8aa572fd82f7750c32a4069fb76e063',
    'third_party/libc++/src/src/support/runtime/stdexcept_default.ipp': '4f4a99af12f8a6c2d6eeb9894ebd9c4ee524feb3932766251ceced008d2eefc5',
    'third_party/libc++/src/src/system_error.cpp': '32dea8edfe92738c0d35f1edc9fcd6088a30fb9861b57d728674ef23c7b919fe',
    'third_party/llvm-libc/src/src/__support/StringUtil/error_to_string.cpp': '670d4d07e825e449d81d0f94451e3d326c16b185eb00fbc888370fec1ab1c839',
    'third_party/llvm-libc/src/src/string/strerror_r.cpp': 'e8a677f36276abecf6cb1fa93528882518175029bb092812b456f943914cc940',
    # Keep these inputs owned while restoring the original Crubit declarations.
    'third_party/rust-toolchain/lib/third_party/crubit/support/BUILD.gn': 'b4fcd9758d9af5259f4425b07896f0a73d68dda1ddb1b0bc6378765d844baff3',
    'third_party/rust-toolchain/lib/third_party/crubit/support/rs_std/BUILD.gn': '1469769ba02be2d0ec6212ad786ce3ca17ad537ea839a71e82c50cb2b1c10ceb',
    'third_party/rust/sfv/v0_15/wrapper/lib.rs': 'f9dba8ed1a07990af9d577048e41c8800d7463d90d09eac5eac5580af7489525',
    'net/cert/internal/system_trust_store.cc': '7b8a19eb86ed30a2d2b9315fe61696fcd186c7e9c9a6c50dce65080321aea346',
    'base/threading/platform_thread.cc': 'a55c93de98faebc8fa1faa27ea56c1b576bbe9cb4bb5e6a62ee6d877248e8f1c',
    'tools/typescript/ts_library.py': '65386df09493d3a9cf7201321df9930b66c368459d54378afc917b2c24ac788b',
    # Keep Python's generator and imported modules under the same GN root.
    # Dawn's upstream exact expected-input validation stays enabled.
    'third_party/dawn/generator/dawn_gpu_info_generator.py': '60eac0bab246877e325e4472fb7fe363ad87b11ee9f9a4c05e9488e0f13b1e4b',
    'third_party/dawn/generator/dawn_json_generator.py': '74323b3a433c3daee42ffff5e7d0819514c9ecf9849d36c19786bb8386bc43f0',
    'third_party/dawn/generator/dawn_version_generator.py': '060ddf0f89ac1a18174f9465afb9accc89b5141a7606cb43daad590382a4f7ba',
    'third_party/dawn/generator/extract_json.py': '7e3dbd386dc08b94bc38e2d8be058484543699512d60a76b502731d1626405fb',
    'third_party/dawn/generator/generator_lib.py': '045f8b91eaa9793ddd004d610c605ff8dec60abc073de5acb378120870e8421c',
    'third_party/dawn/generator/opengl_loader_generator.py': '244cfb9b4716dee0e56211f5f0c083ff98b6f38b7fc808eb91e54a8236d96ebb',
    'third_party/dawn/generator/webgpu_docs_utility.py': 'c35eecff650c6b43f6fa188eed62390384506109c76a4bdc0d7bf09fabe5ecb1',
}

# BoringSSL traverses sibling directories with quoted relative includes.
# A linked directory can carry a subsequent ".." back into the shared tree.
RELATIVE_INCLUDE_TREES = {
    'third_party/boringssl/src/crypto/internal.h': 'third_party/boringssl/src',
    'third_party/gemmlowp/src/internal/platform.h': 'third_party/gemmlowp/src',
}


def private_target(view, rel):
    parent = candidate.materialize_parents(view, rel)
    if parent.resolve() != view and view not in parent.resolve().parents:
        raise SystemExit('platform parent escaped the private view: ' + str(parent))
    return parent / Path(rel).name


def materialize_typescript(view, expected_origin=None):
    """Keep the compiler's adjacent standard declarations inside the GN view."""
    view = view.resolve()
    receipt = view / 'gtos-typescript-toolchain.json'
    if candidate.under_shared(view) or not (view / '.gn').is_file():
        raise SystemExit('expected an existing private composed GN view: ' + str(view))
    if receipt.exists() or receipt.is_symlink():
        raise SystemExit('refusing to overwrite this TypeScript toolchain: ' + str(receipt))
    origin = (view / TYPESCRIPT_LIBRARY).resolve(strict=True)
    if view in origin.parents or (expected_origin and origin != expected_origin.resolve(strict=True)):
        raise SystemExit('unexpected TypeScript toolchain origin: ' + str(origin))
    members = sorted(origin.iterdir())
    names = {member.name for member in members}
    if not {'tsc', 'lib.es5.d.ts', 'lib.esnext.full.d.ts'} <= names or any(
            not member.is_file() or (member.name not in ('tsc', 'tsc.sig')
                                      and not member.name.endswith('.d.ts')) for member in members):
        raise SystemExit('incomplete or unexpected TypeScript package: ' + str(origin))
    with (origin / 'tsc').open('rb') as compiler:
        elf = compiler.read(20)
    if elf[:6] != b'\x7fELF\x02\x01' or elf[18:20] != b'\x3e\x00':
        raise SystemExit('expected the Linux x86-64 TypeScript compiler')

    target = private_target(view, TYPESCRIPT_LIBRARY)
    if not target.is_symlink() or target.resolve(strict=True) != origin:
        raise SystemExit('expected the TypeScript toolchain link to its checked origin')
    temporary = target.with_name('lib-materialized')
    temporary.mkdir()

    def identity(path):
        return {'bytes': path.stat().st_size, 'sha256': candidate.digest(path)}

    files = {}
    for member in members:
        expected = identity(member)
        destination = temporary / member.name
        with member.open('rb') as source, destination.open('xb') as output:
            shutil.copyfileobj(source, output)
        destination.chmod(0o555 if member.name == 'tsc' else 0o444)
        if identity(destination) != expected or identity(member) != expected:
            raise SystemExit('TypeScript toolchain changed during copy: ' + str(member))
        files[member.name] = expected
    original_link = os.readlink(target)
    target.unlink()
    try:
        temporary.rename(target)
    except OSError:
        target.symlink_to(original_link)
        raise
    record = {'directory': str(target), 'origin': str(origin),
              'executable': str(target / 'tsc'), 'files': files}
    with receipt.open('x') as stream:
        json.dump(record, stream, indent=2)
    receipt.chmod(0o444)
    return record


def addition_source(view, target, source):
    if source.startswith('//'):
        relative = Path(source[2:])
        if relative.is_absolute() or '..' in relative.parts or target not in ADDITION_SHA256:
            raise SystemExit('expected a pinned addition from the composed source view: ' + source)
        return view / relative
    return HERE / source


def apply(view):
    view = view.resolve()
    if candidate.under_shared(view) or not (view / '.gn').is_file():
        raise SystemExit('expected an existing private composed GN view: ' + str(view))
    receipt = view / 'gtos-platform.json'
    if receipt.exists():
        raise SystemExit('refusing to overwrite this platform generation: ' + str(receipt))
    if not PATCHED_ADDITIONS <= ADDITIONS.keys() & ADDITION_SHA256.keys():
        raise SystemExit('patched additions must have a pinned origin')
    for rel, expected in INPUTS.items():
        if candidate.digest(view / rel) != expected:
            raise SystemExit('platform input changed: ' + rel)
    for rel, expected in MATERIALIZED.items():
        if candidate.digest(view / rel) != expected:
            raise SystemExit('materialized input changed: ' + rel)
    for rel, source in ADDITIONS.items():
        target = view / rel
        if target.exists() or target.is_symlink():
            raise SystemExit('refusing to overwrite platform addition: ' + rel)
        path = addition_source(view, rel, source)
        if not path.is_file():
            raise SystemExit('platform addition is missing: ' + source)
        expected = ADDITION_SHA256.get(rel)
        if expected is not None and candidate.digest(path) != expected:
            raise SystemExit('qualified addition changed: ' + rel)
        if rel in PATCHED_ADDITIONS:
            patch = HERE / 'patches' / candidate.patch_name(rel)
            subprocess.run(['/usr/bin/patch', '--dry-run', '--batch', '--fuzz=0',
                            '--input', str(patch), str(path)], check=True)
    for rel in INPUTS:
        patch = HERE / 'patches' / candidate.patch_name(rel)
        subprocess.run(['/usr/bin/patch', '--dry-run', '--batch', '--fuzz=0',
                        '--input', str(patch), str((view / rel).resolve())], check=True)
    real_directories = []
    for header, root in RELATIVE_INCLUDE_TREES.items():
        if header not in INPUTS:
            continue
        origin = (view / root).resolve()
        for current, children, _ in os.walk(origin):
            current = Path(current)
            children[:] = sorted(name for name in children if not name.startswith('.'))
            if any((current / name).is_symlink() for name in children):
                raise SystemExit('relative include tree contains a directory link: ' + str(current))
            rel = (Path(root) / current.relative_to(origin)).as_posix()
            parent = private_target(view, rel + '/.gtos-layout').parent
            if parent.resolve() != parent:
                raise SystemExit('relative include tree escaped the view: ' + rel)
            real_directories.append(rel)
    applied = []
    for rel, expected in MATERIALIZED.items():
        target = private_target(view, rel)
        if target.is_symlink():
            origin = target.resolve()
            target.unlink()
            shutil.copyfile(origin, target)
        if candidate.digest(target) != expected:
            raise SystemExit('materialized input changed during copy: ' + rel)
        applied.append({'path': rel, 'origin_sha256': expected,
                        'sha256': expected, 'materialized': True})
    for rel, expected in INPUTS.items():
        target = private_target(view, rel)
        if target.is_symlink():
            origin = target.resolve()
            target.unlink()
            shutil.copyfile(origin, target)
        patch = HERE / 'patches' / candidate.patch_name(rel)
        subprocess.run(['/usr/bin/patch', '--batch', '--fuzz=0', '--input', str(patch), str(target)], check=True)
        applied.append({'path': rel, 'origin_sha256': expected,
                        'patch_sha256': candidate.digest(patch), 'sha256': candidate.digest(target)})
    added = []
    for rel, source in ADDITIONS.items():
        target = private_target(view, rel)
        shutil.copyfile(addition_source(view, rel, source), target)
        digest = candidate.digest(target)
        expected = ADDITION_SHA256.get(rel)
        if expected is not None and digest != expected:
            raise SystemExit('qualified addition changed during copy: ' + rel)
        entry = {'path': rel, 'source': source, 'sha256': digest}
        if rel in PATCHED_ADDITIONS:
            patch = HERE / 'patches' / candidate.patch_name(rel)
            subprocess.run(['/usr/bin/patch', '--batch', '--fuzz=0', '--input', str(patch), str(target)], check=True)
            entry.update(origin_sha256=digest, patch_sha256=candidate.digest(patch),
                         sha256=candidate.digest(target))
        added.append(entry)
    with receipt.open('x') as handle:
        json.dump({'files': applied, 'additions': added,
                   'real_directories': real_directories}, handle, indent=2)
        handle.write('\n')
    print(json.dumps({'view': str(view), 'applied': applied, 'additions': added}, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('view', type=Path)
    parser.add_argument('--materialize-typescript', action='store_true',
                        help='copy native TypeScript tools and declarations into a private browser view')
    args = parser.parse_args()
    if args.materialize_typescript:
        print(json.dumps(materialize_typescript(args.view)))
    else:
        apply(args.view)
