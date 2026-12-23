{
    "Iso3D": {
        "Component": [
            "BumpYellow",
            "Jade",
            "PinkAlabaster",
            "NBglass",
            "Ruby_Glass",
            "Yellow_Glass",
            "Vicks",
            "Silver",
            "Gold",
            "Copper",
            "Chrome",
            "Brass",
            "Bronze"
        ],
        "Fxyz": [
            "sqrt((x-(0))^2+(y-(0))^2+(z-(0))^2)-1.0",
            "sqrt((x-(2))^2+(y-(0))^2+(z-(0))^2)-1.0",
            "sqrt((x-(4))^2+(y-(0))^2+(z-(0))^2)-1.0",
            "sqrt((x-(-2))^2+(y-(0))^2+(z-(0))^2)-1.0",
            "sqrt((x-(-4))^2+(y-(0))^2+(z-(0))^2)-1.0",
            "sqrt((x-(-6))^2+(y-(0))^2+(z-(0))^2)-1.0",
            "sqrt((x-(-8))^2+(y-(0))^2+(z-(0))^2)-1.0",
            "sqrt((x-(-12))^2+(y-(-4))^2+(z-(0.5))^2)-1.5",
            "sqrt((x-(-9))^2+(y-(-4))^2+(z-(0.5))^2)-1.5",
            "sqrt((x-(-6))^2+(y-(-4))^2+(z-(0.5))^2)-1.5",
            "sqrt((x-(-3))^2+(y-(-4))^2+(z-(0.5))^2)-1.5",
            "sqrt((x-(0))^2+(y-(-4))^2+(z-(0.5))^2)-1.5",
            "sqrt((x-(3))^2+(y-(-4))^2+(z-(0.5))^2)-1.5"
        ],
        "Name": [
            "Pov_Starter"
        ],
        "Xmax": [
            "5.5"
        ],
        "Xmin": [
            "-13.5"
        ],
        "Ymax": [
            "1.5"
        ],
        "Ymin": [
            "-5.5"
        ],
        "Zmax": [
            "2.05"
        ],
        "Zmin": [
            "-1.05"
        ],
        "Description": [
            "A MathMod port of the classic POV-Ray starter scene: the front row shows a bump-mapped yellow sphere (Materials[].Name BumpYellow \u2014 normal{bumps 0.3 scale 0.1}), Jade and PinkAlabaster stones, and four solid glasses (NBglass, Ruby_Glass, Yellow_Glass, Vicks_Bottle_Glass \u2014 each its own per-component glass with a POV interior fade); the back row is six metals (Silver, Gold, Copper, Polished_Chrome, New_Brass, Bright_Bronze \u2014 tinted mirror bodies with suppressed diffuse). The 'Materials' array is component-aligned and supports textures.inc-style presets or explicit Pigment/Normal/Finish/Metal/Glass keys. Render with Ctrl+Alt+T."
        ]
    },
    "Materials": [
        {
            "Name": "BumpYellow"
        },
        {
            "Name": "Jade"
        },
        {
            "Name": "PinkAlabaster"
        },
        {
            "Name": "NBglass"
        },
        {
            "Name": "Ruby_Glass"
        },
        {
            "Name": "Yellow_Glass"
        },
        {
            "Name": "Vicks_Bottle_Glass"
        },
        {
            "Name": "Silver_Metal"
        },
        {
            "Name": "Gold_Metal"
        },
        {
            "Name": "Copper_Metal"
        },
        {
            "Name": "Polished_Chrome"
        },
        {
            "Name": "New_Brass"
        },
        {
            "Name": "Bright_Bronze"
        }
    ],
    "Texture": {
        "Colors": [
            "R=0.8",
            "G=0.8",
            "B=0.8",
            "T=1"
        ],
        "Name": "",
        "Noise": ""
    },
    "RayTrace": {
        "Global": {
            "Samples": 4
        },
        "Lighting": {
            "Shadows": true,
            "SoftRadius": 0.15,
            "Lights": [
                {
                    "Type": "point",
                    "Position": [
                        5,
                        15,
                        18
                    ],
                    "Intensity": 1.4
                },
                {
                    "Type": "point",
                    "Position": [
                        -2,
                        -10,
                        20
                    ],
                    "Intensity": 1.0
                }
            ]
        },
        "Background": {
            "Top": [
                0.25,
                0.42,
                0.85
            ],
            "Bottom": [
                0.85,
                0.9,
                1.0
            ],
            "Axis": [
                0,
                0,
                1
            ]
        },
        "Floor": true,
        "AmbientOcclusion": {
            "Radius": 0.1,
            "Intensity": 0.6
        }
    }
}
