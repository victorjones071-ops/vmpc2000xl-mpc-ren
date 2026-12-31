#!/bin/bash
pkill -9 -i vmpc2000xl 2>/dev/null
pkill -9 -f OpenMPC3000 2>/dev/null
sleep 1
cd ~/OpenMPC3000 && ./OpenMPC3000 --bridge &
sleep 2
aconnect "OpenMPC3000:0" "Midi Through:0" 2>/dev/null
~/vmpc-juce/build/vmpc2000xl_artefacts/Release/Standalone/VMPC2000XL
pkill -9 -f OpenMPC3000 2>/dev/null
