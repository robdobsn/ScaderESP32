# Set the target Espressif chip
set(IDF_TARGET "esp32s3")

# Include common features
include("${BUILD_CONFIG_DIR}/../Common/features.cmake")

# The opener has an I2C bus (AS5600 angle sensor) so it needs RaftI2C
list(APPEND RAFT_COMPONENTS RaftI2C@v1.27.0)
add_compile_definitions(SCADER_BUS_I2C)

# Set door opener features
add_compile_definitions(HW_DEF_DOOR_OPENER)

#add_compile_definitions(DEBUG_USING_GLOBAL_VALUES)
#add_compile_definitions(DEBUG_NETWORK_EVENTS_DETAIL)
#add_compile_definitions(DEBUG_LIST_SYSMODS)