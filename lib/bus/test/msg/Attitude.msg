# For the tests. The fields are not in the order of memory on purpose.
uint8 SOURCE_NONE=0
uint8 SOURCE_IMU=1
uint8 source
Quaternionf q
Vector3f rate     # rad/s, body frame
uint64 count
bool valid
