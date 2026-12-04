find_package(Qt6 REQUIRED COMPONENTS Test)

qt_add_executable(searchenginetest searchenginetest.cpp)
target_link_libraries(searchenginetest PRIVATE lvdCore Qt6::Test)
add_test(NAME SearchEngineTest COMMAND searchenginetest)

qt_add_executable(opsenginetest opsenginetest.cpp)
target_link_libraries(opsenginetest PRIVATE lvdCore Qt6::Test)
add_test(NAME OpsEngineTest COMMAND opsenginetest)

qt_add_executable(foldercomparetest foldercomparetest.cpp)
target_link_libraries(foldercomparetest PRIVATE lvdCore Qt6::Test)
add_test(NAME FolderCompareTest COMMAND foldercomparetest)

qt_add_executable(shortcutmanagertest shortcutmanagertest.cpp)
target_link_libraries(shortcutmanagertest PRIVATE lvdUi Qt6::Test)
add_test(NAME ShortcutManagerTest COMMAND shortcutmanagertest)

qt_add_executable(fileclipboardtest fileclipboardtest.cpp)
target_link_libraries(fileclipboardtest PRIVATE lvdUi Qt6::Test)
add_test(NAME FileClipboardTest COMMAND fileclipboardtest)

qt_add_executable(contentsearchtest contentsearchtest.cpp)
target_link_libraries(contentsearchtest PRIVATE lvdCore Qt6::Test)
add_test(NAME ContentSearchTest COMMAND contentsearchtest)

qt_add_executable(filesystemmodeltest filesystemmodeltest.cpp)
target_link_libraries(filesystemmodeltest PRIVATE lvdCore Qt6::Test)
add_test(NAME FileSystemModelTest COMMAND filesystemmodeltest)

qt_add_executable(drivelisttasktest drivelisttasktest.cpp)
target_link_libraries(drivelisttasktest PRIVATE lvdCore Qt6::Test)
add_test(NAME DriveListTaskTest COMMAND drivelisttasktest)

qt_add_executable(checksumtasktest checksumtasktest.cpp)
target_link_libraries(checksumtasktest PRIVATE lvdCore Qt6::Test)
add_test(NAME ChecksumTaskTest COMMAND checksumtasktest)

find_package(LibArchive 3.4 REQUIRED)
qt_add_executable(customactionmanagertest customactionmanagertest.cpp)
target_link_libraries(customactionmanagertest PRIVATE lvdUi Qt6::Test)
add_test(NAME CustomActionManagerTest COMMAND customactionmanagertest)

qt_add_executable(archivereadertest archivereadertest.cpp)
target_link_libraries(archivereadertest PRIVATE lvdCore LibArchive::LibArchive Qt6::Test)
add_test(NAME ArchiveReaderTest COMMAND archivereadertest)

qt_add_executable(portablesettingstest portablesettingstest.cpp)
target_link_libraries(portablesettingstest PRIVATE lvdCore Qt6::Test)
add_test(NAME PortableSettingsTest COMMAND portablesettingstest)

qt_add_executable(sessionmanagertest sessionmanagertest.cpp)
target_link_libraries(sessionmanagertest PRIVATE lvdCore Qt6::Test)
add_test(NAME SessionManagerTest COMMAND sessionmanagertest)

qt_add_executable(fsutiltest fsutiltest.cpp)
target_link_libraries(fsutiltest PRIVATE lvdCore Qt6::Test)
add_test(NAME FsUtilTest COMMAND fsutiltest)

qt_add_executable(layouttest layouttest.cpp)
target_link_libraries(layouttest PRIVATE lvdUi Qt6::Test)
add_test(NAME LayoutTest COMMAND layouttest)

# Deliberately not add_test()'d -- see perftest.cpp's doc comment. It's a
# QBENCHMARK-based timing suite, not a pass/fail check, and each run takes
# far longer than the rest of the suite combined; run it directly instead.
qt_add_executable(perftest perftest.cpp)
target_link_libraries(perftest PRIVATE lvdCore Qt6::Test)
