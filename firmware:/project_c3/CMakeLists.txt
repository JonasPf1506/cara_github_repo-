cmake_minimum_required(VERSION 3.16)

# Hier werden die gemeinsam genutzten Komponenten gefunden (aus firmware/components)
list(APPEND EXTRA_COMPONENT_DIRS "../components")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(project_c6)
