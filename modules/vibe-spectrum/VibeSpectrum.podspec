# ★★★ THE NATIVE SPECTRUM PATH ON iOS / iPad / Mac (Stuart 12-13: "iOS needs a full native build like android" — the app was
#     unusable at full span on the Air's RX888, its JS thread 96 % busy). The SAME C++ as Android (android/app/src/main/cpp/
#     spectrum — one source; the .cpp here only #include it) + the iOS socket and the runtime install (VibeSpecSocket.mm).
#     docs/NATIVE-SPECTRUM-ENGINE.md.
Pod::Spec.new do |s|
  s.name         = 'VibeSpectrum'
  s.version      = '1.0.0'
  s.summary      = 'VibeSDR native spectrum engine + spectrum socket for iOS (shared C++ with Android).'
  s.homepage     = 'https://github.com/Stuey3D/VibeSDR'
  s.license      = { :type => 'GPLv3' }
  s.author       = 'VibeSDR'
  s.platform     = :ios, '16.4'
  s.source       = { :path => '.' }

  s.source_files = '*.{mm,cpp,h}', 'include/**/*.h'
  s.public_header_files = []
  s.libraries    = 'c++', 'z'
  s.frameworks   = 'Foundation', 'Metal', 'QuartzCore', 'UIKit', 'CoreText', 'CoreGraphics'   # ★★★ 12-17 the native GPU renderer (VibeGpuWaterfall.mm) + the GPU meters' glyphs (VibeGpuMeterCore.mm)

  s.dependency 'React-Core'
  s.dependency 'React-jsi'
  s.dependency 'react-native-skia'
  s.dependency 'VibeLocalSDR'   # ★ vibedsp (SpectrumProcessor …) lives in its static lib

  s.pod_target_xcconfig = {
    'CLANG_CXX_LANGUAGE_STANDARD' => 'c++20',   # as Android's CMake (vibespectrum CXX_STANDARD 20)
    'CLANG_CXX_LIBRARY' => 'libc++',
    'HEADER_SEARCH_PATHS' => [
      '"$(PODS_TARGET_SRCROOT)/include"',
      '"$(PODS_TARGET_SRCROOT)/../../android/app/src/main/cpp"',
      '"$(PODS_TARGET_SRCROOT)/../../android/app/src/main/cpp/spectrum"',
      '"$(PODS_TARGET_SRCROOT)/../../android/app/src/main/cpp/vibedsp"',
      '"$(PODS_TARGET_SRCROOT)/../../node_modules/@shopify/react-native-skia/cpp"',
    ].join(' '),
  }
end
