# Compare stdout separately so that diagnostics never become CSV records.
function(check_csv expected)
    execute_process(COMMAND "${PROGRAM}" "${SAMPLE}" ${ARGN}
        RESULT_VARIABLE status OUTPUT_VARIABLE csv ERROR_VARIABLE diagnostic)
    if(NOT status STREQUAL "0" OR NOT csv STREQUAL "fid,is_null,value\n${expected}")
        message(FATAL_ERROR "Unexpected export (${status})\n${diagnostic}\n${csv}")
    endif()
endfunction()

set(points "2,0,\"Olympic Park\"\n3,0,\"CBD Center\"\n")
check_csv("${points}4,0,\"EmptyPoint\"\n" root_points point_name "point_id >= 2")
check_csv("${points}" root_points point_name "point_id >= 2" 116 39 117 40)
check_csv("" root_points point_name "point_id > 4")
check_csv("1,0,\"Chang'an Avenue\"\n2,0,\"Hutong Lane\"\n5,0,\"Service Road 1\"\n6,0,\"Extension Road\"\n"
          /TransportFD/roads name "status = 'OPEN'")
check_csv("4,1,\n" /AdminFD/parcels owner "parcel_id = 4")
check_csv("3,0,\"CBD Center\"\n" root_points point_name "point_id >= 2" 116.45 39.89 116.49 39.94)

execute_process(COMMAND "${PROGRAM}" "${SAMPLE}" root_points elevation
    RESULT_VARIABLE status OUTPUT_VARIABLE csv ERROR_VARIABLE diagnostic)
if(NOT status STREQUAL "1" OR NOT csv STREQUAL "" OR NOT diagnostic MATCHES "String field")
    message(FATAL_ERROR "Unexpected result for a numeric field: ${status} ${diagnostic} ${csv}")
endif()
