//Maya ASCII 2024 scene
//Name: cube.ma
//Codeset: UTF-8
requires maya "2024";
currentUnit -l centimeter -a degree -t film;
createNode transform -n "pCube1";
	rename -uid "00000000-0000-0000-0000-000000000001";
	setAttr ".t" -type "double3" 0 0.5 0 ;
	setAttr ".s" -type "double3" 1 1 1 ;
createNode mesh -n "pCubeShape1" -p "pCube1";
	rename -uid "00000000-0000-0000-0000-000000000002";
	setAttr -k off ".v";
	setAttr ".vir" yes;
	setAttr ".vif" yes;
createNode polyCube -n "polyCube1";
	rename -uid "00000000-0000-0000-0000-000000000003";
	setAttr ".w" 2;
	setAttr ".h" 2;
	setAttr ".d" 2;
	setAttr ".cuv" 4;
createNode animCurveTA -n "pCube1_rotateY";
	rename -uid "00000000-0000-0000-0000-000000000004";
	setAttr ".tan" 18;
	setAttr -s 2 ".ktv[0:1]"  1 0 48 90;
	setAttr -s 2 ".kit[0:1]"  2 2;
	setAttr -s 2 ".kot[0:1]"  2 2;
createNode animCurveTL -n "pCube1_translateX";
	rename -uid "00000000-0000-0000-0000-000000000005";
	setAttr ".tan" 18;
	setAttr -s 3 ".ktv[0:2]"  1 -1 24 0 48 1;
createNode script -n "sceneConfigurationScriptNode";
	rename -uid "00000000-0000-0000-0000-000000000006";
	setAttr ".b" -type "string" "playbackOptions -min 1 -max 48 -ast 1 -aet 48 ";
	setAttr ".st" 6;
connectAttr "pCube1_translateX.o" "pCube1.tx";
connectAttr "pCube1_rotateY.o" "pCube1.ry";
connectAttr "polyCube1.out" "pCubeShape1.i";
// End of cube.ma
