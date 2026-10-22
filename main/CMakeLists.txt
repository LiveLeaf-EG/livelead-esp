idf_component_register(SRCS "main.c"
                    INCLUDE_DIRS "."
                    REQUIRES 
                        cjson 
                        fatfs 
                        esp_http_server 
                        esp_wifi 
                        nvs_flash
                        esp_event
                        dns_server
                        driver)

fatfs_create_spiflash_image(storage "storage" FLASH_IN_PROJECT PRESERVE_TIME)
# fatfs_create_rawflash_image(storage "storage" FLASH_IN_PROJECT PRESERVE_TIME)

# if(CONFIG_FATFS_MODE_READ_ONLY)
# fatfs_create_rawflash_image(storage ${image} "./storage" PRESERVE_TIME)
# else()
# fatfs_create_spiflash_image(storage ${image} FLASH_IN_PROJECT PRESERVE_TIME)
# endif()