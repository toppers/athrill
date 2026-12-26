param set EKF2_MAG_DECL 15.0
mavlink stop -d /dev/ttyS3
uxrce_dds_client start -t serial -d /dev/ttyS3 -b 921600
