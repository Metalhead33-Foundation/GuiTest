# ShaderGen and ScriptingGen are added directly from the root CMakeLists.txt before Lib/
# so Lotte and UnitTests can depend on them cleanly.
add_subdirectory(AssetConverter)
add_subdirectory(AssetPacker)
add_subdirectory(VoiceAnalyser)
