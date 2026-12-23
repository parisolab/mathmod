{
    "Iso3D": {
        "Component": [
            "Blob"
        ],
        "Description": [
            "A golden honey puddle with a droplet \u2014 subsurface translucency (Materials 'Honey'): the diffuse lobe wraps past the terminator and light bleeds through the body with a squared-albedo amber tint. The key light sits BEHIND the blob so the glow-through is visible; sticky 90-shininess glint on top. Hex floor with radial fade, filmic tone mapping, fBm sky."
        ],
        "Fxyz": [
            "min(sqrt(x*x+y*y+((z-0.42)/0.42)*((z-0.42)/0.42))-0.95,sqrt(x*x+y*y+(z-1.05)*(z-1.05))-0.38)"
        ],
        "Name": [
            "Honey_Drop"
        ],
        "RTSphereTrace": false,
        "Xmax": [
            "1.3"
        ],
        "Xmin": [
            "-1.3"
        ],
        "Ymax": [
            "1.3"
        ],
        "Ymin": [
            "-1.3"
        ],
        "Zmax": [
            "1.7"
        ],
        "Zmin": [
            "-0.05"
        ]
    },
    "Materials": [
        {
            "Name": "Honey"
        }
    ],
    "RayTrace": {
        "AmbientOcclusion": {
            "Intensity": 0.2,
            "Radius": 0.06
        },
        "Background": {
            "Axis": [
                0,
                0,
                1
            ],
            "Bottom": [
                0.62,
                0.62,
                0.92
            ],
            "Clouds": 0.6,
            "GradientPower": 5,
            "Top": [
                0.28,
                0.3,
                0.98
            ]
        },
        "Camera": {
            "FOV": 42,
            "Position": [
                0.8,
                -4.6,
                1.9
            ],
            "Target": [
                0,
                0,
                0.55
            ],
            "Up": [
                0,
                0,
                1
            ]
        },
        "Floor": {
            "Cells": 7,
            "Checker": true,
            "DistanceFade": 0.006,
            "High": 0.85,
            "Low": 0.34,
            "Pattern": "hex"
        },
        "Global": {
            "Samples": 4,
            "ToneMapping": "filmic"
        },
        "Lighting": {
            "Lights": [
                {
                    "Type": "area",
                    "Position": [
                        -1.0,
                        5.5,
                        3.6
                    ],
                    "Color": [
                        1,
                        0.97,
                        0.9
                    ],
                    "Intensity": 2.6,
                    "Radius": 0.1,
                    "Shininess": 90,
                    "Ambient": [
                        0.1,
                        0.1,
                        0.12
                    ]
                },
                {
                    "Type": "point",
                    "Position": [
                        3.0,
                        -3.5,
                        3.0
                    ],
                    "Color": [
                        0.75,
                        0.8,
                        1.0
                    ],
                    "Intensity": 1.0,
                    "Shininess": 30,
                    "Ambient": [
                        0.05,
                        0.05,
                        0.07
                    ]
                }
            ],
            "Shadows": true,
            "SoftRadius": 0.12
        }
    }
}
