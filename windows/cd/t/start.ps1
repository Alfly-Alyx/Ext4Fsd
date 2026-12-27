# At each logon: starts the test suite put in C:\t (first.ps1), once.
if ((Test-Path C:\t\first.ps1) -and !(Test-Path C:\bench\started)) { 'x' > C:\bench\started; & C:\t\first.ps1 }
