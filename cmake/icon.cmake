# The plugin's icon on every macOS bundle it builds (the app, the CLAP, the VST3 and the AU), so Finder,
# Spotlight and the Dock show it. assets/icon.icns is built from assets/icon.svg by scripts/make-icon.sh.
function(add_bundle_icon target icns)
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:${target}>/Resources"
    COMMAND ${CMAKE_COMMAND} -E copy "${icns}" "$<TARGET_BUNDLE_CONTENT_DIR:${target}>/Resources/Icon.icns"
    COMMAND plutil -replace CFBundleIconFile -string Icon "$<TARGET_BUNDLE_CONTENT_DIR:${target}>/Info.plist"
    VERBATIM)
endfunction()
