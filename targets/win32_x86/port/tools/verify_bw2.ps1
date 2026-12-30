# Shared host, build, live F7 route, F6 and staging gates are in verify_halo.ps1.
[CmdletBinding(PositionalBinding=$false)]
param(
    [Parameter(Mandatory,Position=0)][string]$Media,
    [ValidatePattern('^[a-fA-F0-9]{40}$')][string]$Revision,  # git archive only
    [ValidateSet(1,2)][int]$Slot = 1,
    [Parameter(ValueFromRemainingArguments)][string[]]$CompilerArgs,
    [Alias('guest-compiler')][ValidateSet('clang-cl','msvc')][string]$GuestCompiler = 'clang-cl',
    [ValidateRange(1,10)][int]$Jobs = 2,
    [string]$Python = 'python',
    [ValidateSet('NOFULLSCREEN','NOFULLSCREEN NEWGAME')][string]$GuestArgs,
    [string]$Merged
)
& "$PSScriptRoot\verify_halo.ps1" -Game bw2 @PSBoundParameters
