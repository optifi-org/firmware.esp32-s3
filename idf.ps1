param(
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$IdfArguments
)

$ErrorActionPreference = "Stop"
$IdfRoot = "C:\esp\v6.0.1\esp-idf"

. "$IdfRoot\export.ps1"
idf.py @IdfArguments
