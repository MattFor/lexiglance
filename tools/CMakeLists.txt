# Developer tools, not installed. ocrbench is the driver of the OCR benchmark
# (tools/ocr-bench/run.sh): the daemon's own screen reading, pointed at pictures.
add_executable(ocrbench ocr-bench/bench.cpp)
target_include_directories(ocrbench PRIVATE ${PROJECT_SOURCE_DIR}/src/platform)
target_link_libraries(ocrbench PRIVATE lexiglance::platform lexiglance::ocr
                                       lexiglance::options)

# translatebench is the driver of the translation benchmark
# (tools/translate-bench/run.sh): the daemon's tokenizer, model and choice of
# sentence.
add_executable(
    translatebench
    translate-bench/bench.cpp ${PROJECT_SOURCE_DIR}/apps/daemon/Anki.cpp
    ${PROJECT_SOURCE_DIR}/apps/daemon/Audio.cpp
    ${PROJECT_SOURCE_DIR}/apps/daemon/ChatModel.cpp
    ${PROJECT_SOURCE_DIR}/apps/daemon/Translation.cpp)
target_include_directories(
    translatebench PRIVATE ${PROJECT_SOURCE_DIR}/src/platform
                           ${PROJECT_SOURCE_DIR}/apps/daemon)
target_link_libraries(
    translatebench PRIVATE lexiglance::platform lexiglance::net
                           lexiglance::translate lexiglance::options)
