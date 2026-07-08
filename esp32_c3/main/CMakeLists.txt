set(srcs "ble_spp_server_demo.c"
         "i2c_bus.c"
         "gd60914_sensor.c"
         "mks142_sensor.c"
         "ads1115.c"
         "blood_pressure.c")

if(CONFIG_EXAMPLE_ENABLE_RF_TESTING_CONFIGURATION_COMMAND)
list(APPEND srcs
     "rf_tesing_configuration_cmd.c")
endif()

idf_component_register(SRCS "${srcs}"
                    INCLUDE_DIRS ".")
