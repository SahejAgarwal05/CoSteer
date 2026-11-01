################################################################################
# Automatically-generated file. Do not edit!
################################################################################

# Add inputs and outputs from these tool invocations to the build variables 
C_SRCS += \
../freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/mpu_wrappers_v2_asm.c \
../freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/port.c \
../freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/portasm.c 

C_DEPS += \
./freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/mpu_wrappers_v2_asm.d \
./freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/port.d \
./freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/portasm.d 

OBJS += \
./freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/mpu_wrappers_v2_asm.o \
./freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/port.o \
./freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/portasm.o 


# Each subdirectory must supply rules for building sources it contributes
freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/%.o: ../freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/%.c freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/subdir.mk
	@echo 'Building file: $<'
	@echo 'Invoking: MCU C Compiler'
	arm-none-eabi-gcc -D__REDLIB__ -DCPU_MCXC444VLH -DCPU_MCXC444VLH_cm0plus -DSDK_OS_BAREMETAL -DSDK_DEBUGCONSOLE=1 -DCR_INTEGER_PRINTF -DPRINTF_FLOAT_ENABLE=0 -DSDK_DEBUGCONSOLE_UART -DSERIAL_PORT_TYPE_UART=1 -DSDK_OS_FREE_RTOS -D__MCUXPRESSO -D__USE_CMSIS -DDEBUG -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\board" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\source" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\drivers" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\CMSIS" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\CMSIS\m-profile" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\utilities" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\utilities\debug_console\config" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\device" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\device\periph2" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\utilities\debug_console" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\component\serial_manager" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\component\lists" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\utilities\str" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\component\uart" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\freertos\freertos-kernel-upstream\include" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\freertos\freertos-kernel\include" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\freertos\freertos-kernel-upstream\portable\GCC\ARM_CM0" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\freertos\freertos-kernel\template" -I"C:\Users\boonl\Documents\GitHub\FuckCG2271\mcxc_project\freertos\freertos-kernel\template\ARM_CM0" -O0 -fno-common -g3 -gdwarf-4 -Wall -c -ffunction-sections -fdata-sections -fno-builtin -fmerge-constants -fmacro-prefix-map="$(<D)/"= -mcpu=cortex-m0plus -mthumb -D__REDLIB__ -fstack-usage -specs=redlib.specs -MMD -MP -MF"$(@:%.o=%.d)" -MT"$(@:%.o=%.o)" -MT"$(@:%.o=%.d)" -o "$@" "$<"
	@echo 'Finished building: $<'
	@echo ' '


clean: clean-freertos-2f-freertos-2d-kernel-2d-upstream-2f-portable-2f-GCC-2f-ARM_CM0

clean-freertos-2f-freertos-2d-kernel-2d-upstream-2f-portable-2f-GCC-2f-ARM_CM0:
	-$(RM) ./freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/mpu_wrappers_v2_asm.d ./freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/mpu_wrappers_v2_asm.o ./freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/port.d ./freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/port.o ./freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/portasm.d ./freertos/freertos-kernel-upstream/portable/GCC/ARM_CM0/portasm.o

.PHONY: clean-freertos-2f-freertos-2d-kernel-2d-upstream-2f-portable-2f-GCC-2f-ARM_CM0

