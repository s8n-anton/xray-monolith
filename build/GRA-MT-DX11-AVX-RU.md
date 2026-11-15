# Сборка GRA MT DX11-AVX

Откройте PowerShell в корне репозитория. Нужны Visual Studio 2022 с инструментами C++ и Windows SDK.

```powershell
git submodule update --init --recursive
$sourceRoot = (Get-Location).Path
$targets = Join-Path $sourceRoot 'build\relative-source-paths.targets'
msbuild src/engine-vs2022.sln /m:1 /nr:false /p:Configuration=DX11-AVX /p:Platform=x64 /p:CL_MPCount=4 "/p:ForceImportBeforeCppTargets=$targets" "/p:XRaySourceRoot=$sourceRoot"
```

Запускайте команду из Developer PowerShell for VS 2022. Движок и соответствующий PDB появятся в `_build/_game/bin_dbg`. Подключённый файл MSBuild сохраняет относительные пути к исходникам в сообщениях движка и указывает имя PDB без абсолютного пути. Храните EXE и PDB одной сборки вместе для разбора дампов.
