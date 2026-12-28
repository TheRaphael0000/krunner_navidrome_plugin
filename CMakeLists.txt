cmake_minimum_required(VERSION 3.16)

project(krunner_navidrome VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(ECM 6.0 REQUIRED NO_MODULE)
list(APPEND CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(FeatureSummary)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network)
find_package(KF6 REQUIRED COMPONENTS CoreAddons Config I18n Runner KCMUtils)

add_definitions(-DTRANSLATION_DOMAIN="krunner_navidrome")

# Runner plugin, installed to <plugindir>/kf6/krunner so KRunner finds it.
kcoreaddons_add_plugin(krunner_navidrome
    SOURCES
        src/navidromerunner.cpp
        src/navidromerunner.h
    INSTALL_NAMESPACE "kf6/krunner"
)
target_link_libraries(krunner_navidrome PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Network
    KF6::Runner
    KF6::CoreAddons
    KF6::ConfigCore
    KF6::I18n
)

# Settings module shown in System Settings > Search (referenced from the
# runner's JSON metadata via X-KDE-ConfigModule).
kcoreaddons_add_plugin(kcm_krunner_navidrome
    SOURCES
        src/navidromeconfig.cpp
        src/navidromeconfig.h
    INSTALL_NAMESPACE "kf6/krunner/kcms"
)
target_link_libraries(kcm_krunner_navidrome PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    KF6::KCMUtils
    KF6::ConfigCore
    KF6::CoreAddons
    KF6::I18n
)

feature_summary(WHAT ALL INCLUDE_QUIET_PACKAGES FATAL_ON_MISSING_REQUIRED_PACKAGES)
