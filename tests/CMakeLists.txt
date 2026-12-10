##
# @file        tests/CMakeLists.txt
# @brief       Unit and integration test targets for OrdnanceComms v0.2.0-alpha.
# @author      John S. Durham
# @date        2026-12-10
# @version     0.2.0-alpha
# @copyright   GNU General Public License v3.0 (GPL-3.0)
# @details     Registers CTest binaries covering PACE routing, EMCON enforcement, SQLite
#              persistence, BrevityCodec binary/CW encoding, PTY serial framing, and IP MANET.
##

add_executable(test_pace_router test_pace_router.cpp)
target_link_libraries(test_pace_router PRIVATE ordnance_comms_core ordnance_warnings)
add_test(NAME test_pace_router COMMAND test_pace_router)

add_executable(test_emcon_guard test_emcon_guard.cpp)
target_link_libraries(test_emcon_guard PRIVATE ordnance_comms_core ordnance_warnings)
add_test(NAME test_emcon_guard COMMAND test_emcon_guard)

add_executable(test_storage test_storage.cpp)
target_link_libraries(test_storage PRIVATE ordnance_comms_core ordnance_warnings)
add_test(NAME test_storage COMMAND test_storage)

add_executable(test_brevity_codec test_brevity_codec.cpp)
target_link_libraries(test_brevity_codec PRIVATE ordnance_comms_core ordnance_warnings)
add_test(NAME test_brevity_codec COMMAND test_brevity_codec)

add_executable(test_serial_framing test_serial_framing.cpp)
target_link_libraries(test_serial_framing PRIVATE ordnance_comms_core ordnance_warnings)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_serial_framing PRIVATE util)
endif()
add_test(NAME test_serial_framing COMMAND test_serial_framing)

add_executable(test_ip_manet test_ip_manet.cpp)
target_link_libraries(test_ip_manet PRIVATE ordnance_comms_core ordnance_warnings)
add_test(NAME test_ip_manet COMMAND test_ip_manet)

add_executable(mock_zmq_publisher mock_zmq_publisher.cpp)
target_link_libraries(mock_zmq_publisher PRIVATE ${ORDNANCE_ZMQ_TARGET} ordnance_warnings)
