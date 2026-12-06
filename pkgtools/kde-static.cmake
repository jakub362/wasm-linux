# Included into every KDE project (wl_kde_build, CMAKE_PROJECT_INCLUDE).
# Every plugin here is static: moc emits static-plugin code for Q_PLUGIN_METADATA
# classes (registered with Q_IMPORT_PLUGIN), also for plugins that their
# project builds as loadable modules (made static by wl_kde_build).
add_compile_definitions(QT_STATICPLUGIN)
