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
set(note Examples/TwoDateNote.trade issuer=A holder=B index=X initial=100)
check_cli(0 "TwoDateNote OK" check Examples/TwoDateNote.trade)
check_cli(0 "observe X@2029-01-05" requirements ${note})
check_cli(
  0
  "pending #1 2028-01-07 A -> B EUR 1080"
  advance
  ${note}
  --through
  2028-01-05
  X@2028-01-05=100
)
check_cli(0 "due #3 2029-01-09 A -> B EUR 550" evaluate ${note} X@2028-01-05=95
          X@2029-01-05=55
)
set(both ${note} --through 2029-01-09 X@2028-01-05=95 X@2029-01-05=60)
check_cli(0
          "if final < 0.60 : false.*read X@2029-01-05 available 2029-01-05 = 60"
          explain ${both}
)
set(record "${OUT}/TwoDateNote.record")
execute_process(
  COMMAND "${CLI}" book ${note} --id T2 OUTPUT_FILE "${record}"
                                                    COMMAND_ERROR_IS_FATAL ANY
)
check_cli(0 "booking T2.*term initial=100.*observe X@2029-01-05" open
          "${record}"
)
check_cli(1 "Usage" open "${record}" --through 2028-01-05)
check_cli(1 "cannot open" open "${OUT}/missing.record")
check_cli(1 "record" open Examples/TwoDateNote.trade)
set(revised "${OUT}/TwoDateNoteRevised.trade")
file(READ Examples/TwoDateNote.trade source)
string(REPLACE "final < 0.60" "final <= 0.60" source "${source}")
file(WRITE "${revised}" "${source}")
list(INSERT both 1 "${revised}")
check_cli(
  0 "first divergent condition.*changed 2029-01-09 A -> B EUR: 1000 => 600"
  compare ${both}
)
check_cli(1 "explain requires --through" explain ${note})
check_cli(2 "missing fixing X@2028-01-05" advance ${note} --through 2028-01-05)
check_cli(1 "duplicate fixing" evaluate ${note} X@2028-01-05=95 X@2028-01-05=94)
check_cli(1 "missing fixing" evaluate ${note})
check_cli(1 "invalid date" advance ${note} --through 2027-02-29)
check_cli(0 "swap syntax only" check Examples/FiveYearOIS.trade bank=A client=B)
set(call
    Examples/VanillaCall.trade
    seller=A
    buyer=B
    underlying=SX5E
    "strike=EUR 100"
    units=10
    expiry=2028-01-05
    settlement=2028-01-07
)
check_cli(0 "due #1 2028-01-07 A -> B EUR 200" evaluate ${call}
          equity:EUR:SX5E@2028-01-05=120
)
check_cli(0 "slot 0 equity \"equity:EUR:SX5E\"" inspect ${call})
check_cli(
  0
  "due #100003 2028-03-31 A -> B USD 5750"
  evaluate
  Examples/FxTarf.trade
  bank=A
  client=B
  fx=WMR
  strike=1.25
  "notional=EUR 100000"
  "target=USD 12000"
  fx:EUR/USD:WMR@2028-01-31=1.3125
  fx:EUR/USD:WMR@2028-02-29=1.1875
  fx:EUR/USD:WMR@2028-03-31=1.375
)
check_cli(1 "Instruments adapter" evaluate Examples/FiveYearOIS.trade bank=A
          client=B
)
