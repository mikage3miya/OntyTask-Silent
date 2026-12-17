param([Parameter(Mandatory)][string[]]$Csv)
$ErrorActionPreference = 'Stop'
foreach ($file in $Csv) {
    $rows = Import-Csv -LiteralPath $file
    $vision = $rows[0].PSObject.Properties.Name -contains 'total'
    $keys = if ($vision) { 'percent','case' } else { 'case' }
    $fields = if ($vision) { 'total','capture','gray','match','filter' } else { 'ms' }
    foreach ($group in ($rows | Group-Object -Property $keys)) {
        if ($group.Count -lt 2) { continue }
        foreach ($field in $fields) {
            $sorted = @($group.Group | Select-Object -Skip 1 | ForEach-Object {
                [double]::Parse($_.$field,[Globalization.CultureInfo]::InvariantCulture)
            } | Sort-Object)
            [pscustomobject]@{
                File=$file; Case=$group.Name; N=$group.Count; Field=$field
                First=$group.Group[0].$field
                P50=$sorted[[math]::Ceiling($sorted.Count*0.50)-1]
                P95=$sorted[[math]::Ceiling($sorted.Count*0.95)-1]
                Max=$sorted[-1]
            }
        }
    }
}
