# Bake the port's own 1-1 model renders into a compact sprite stream.
# Input frames are 1280x720 captures with the upper LCD at (40,120), 2:1.
Add-Type -AssemblyName System.Drawing
$root = Join-Path $PSScriptRoot '../build/nx'
$out = [IO.BinaryWriter]::new([IO.File]::Create((Join-Path $root 'actors.n2a')))
function Write-Actor($name,$x,$y,$w,$h,$boundary) {
    $bmp = [Drawing.Bitmap]::new((Join-Path $root "editor-$name.jpg"))
    $outline = [Drawing.Drawing2D.GraphicsPath]::new()
    $points = for($i=0;$i -lt $boundary.Length;$i+=2) {
        [Drawing.Point]::new($boundary[$i],$boundary[$i+1])
    }
    $outline.AddPolygon([Drawing.Point[]]$points)
    for($j=0;$j -lt $h;$j++){
        for($i=0;$i -lt $w;$i++){
            $u=$x+$i; $v=$y+$j
            if($outline.IsVisible($u,$v)){
                $c=$bmp.GetPixel($u,$v)
                $out.Write($c.R); $out.Write($c.G); $out.Write($c.B); $out.Write([byte]255)
            }else{$out.Write([int]0)}
        }
    }
    $outline.Dispose()
    $bmp.Dispose()
}
try {
    Write-Actor small 372 504 44 56 @(376,521,382,513,399,507,404,508,407,515,413,518,405,520,406,526,414,529,411,534,405,535,406,539,411,540,411,547,406,548,410,555,408,559,395,560,392,557,390,560,376,558,377,552,380,550,374,547,374,541,383,534,380,531,379,525)
    Write-Actor start 240 478 48 82 @(247,497,258,486,272,480,278,481,280,490,286,493,277,496,277,503,284,506,284,511,276,512,276,517,282,523,287,529,286,538,279,539,279,550,283,556,282,560,264,560,262,552,259,560,243,559,247,549,250,541,242,535,243,526,249,523,252,517,259,514,252,508)
    Write-Actor enemy 265 512 44 48 @(269,534,272,524,272,517,276,520,283,515,291,514,295,519,299,520,298,523,308,538,306,544,298,546,297,559,280,560,279,547,268,545,266,539)
}finally{$out.Dispose()}
