# Detiene el receptor (java tools/Receiver.java) lanzado por run_demo.sh
Get-CimInstance Win32_Process -Filter "name='java.exe'" |
    Where-Object { $_.CommandLine -match 'Receiver.java' } |
    ForEach-Object { Stop-Process -Id $_.ProcessId -Force }
