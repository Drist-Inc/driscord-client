set_source_files_properties("${DRISCORD_DSEG_MODEL_PATH}"
    PROPERTIES QT_RESOURCE_ALIAS portrait_pp_humansegv2_lite.dseg)
qt_add_resources(driscord_client camera_model PREFIX "/camera"
    FILES "${DRISCORD_DSEG_MODEL_PATH}")
qt_add_resources(driscord_client camera_model_licenses PREFIX "/licenses/camera"
    BASE "${dseg_SOURCE_DIR}"
    FILES "${dseg_SOURCE_DIR}/LICENSE" "${dseg_SOURCE_DIR}/README.md")
