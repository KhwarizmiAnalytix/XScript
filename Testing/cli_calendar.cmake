# The command line with calendars loaded from holiday rules (DateTime builds).
function(check_cli status expected)
  execute_process(
    COMMAND "${CLI}" ${ARGN}
    RESULT_VARIABLE code
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
  )
  if(NOT "${code}" STREQUAL "${status}" OR NOT "${out}${err}" MATCHES
                                           "${expected}"
  )
    message(FATAL_ERROR "${ARGN} returned ${code}: ${out}${err}")
  endif()
endfunction()
set(note
    Examples/AutocallNote.trade
    issuer=A
    holder=B
    index=SX5E
    "notional=EUR 1000000"
    coupon=0.08
    start=2028-01-14
    maturity=2029-01-14
    roll=MODFOLLOWING,EUTA
    pay_lag=2BD,EUTA
    day_count=ACT/360
)
set(euta --calendar EUTA=Examples/EUTA.holidays)
# 14 April 2028 is Good Friday and 17 April Easter Monday.
check_cli(0 "2028-04-20 A -> B EUR" requirements ${note} ${euta})
set(record "${OUT}/AutocallNote.record")
execute_process(
  COMMAND "${CLI}" book ${note} ${euta} --id T1
  OUTPUT_FILE "${record}" COMMAND_ERROR_IS_FATAL ANY
)
# No --calendar: the record holds what the calendar answered.
check_cli(0 "booking T1.*2028-04-20 A -> B EUR" open "${record}")
check_cli(1 "book requires --id" book ${note} ${euta})
check_cli(1 "DateTime:" book ${note} --id T1)
check_cli(1 "duplicate calendar EUTA" check ${note} ${euta} ${euta})
check_cli(1 "expects NAME=FILE" check ${note} --calendar EUTA)
