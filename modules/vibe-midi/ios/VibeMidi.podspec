require 'json'

package = JSON.parse(File.read(File.join(__dir__, '..', 'package.json')))

# ★★ beta98 VibeMidi — CoreMIDI ports for the controller layer (see ../index.ts). An Expo module, autolinked by
#    use_expo_modules! from modules/ (expo-module.config.json beside package.json).
Pod::Spec.new do |s|
  s.name           = 'VibeMidi'
  s.version        = package['version']
  s.summary        = package['description']
  s.description    = package['description']
  s.license        = package['license']
  s.author         = package['author']
  s.homepage       = package['homepage']
  s.platforms      = { :ios => '16.4' }
  s.swift_version  = '5.9'
  s.source         = { git: 'https://github.com/vibesdr/vibesdr.git' }
  s.static_framework = true

  s.dependency 'ExpoModulesCore'
  s.frameworks = 'CoreMIDI'

  s.source_files = "**/*.{h,m,swift}"
  s.pod_target_xcconfig = {
    'DEFINES_MODULE' => 'YES',
    'SWIFT_COMPILATION_MODE' => 'wholemodule'
  }
end
