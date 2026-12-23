{
    "Iso3D": {
        "Component": [
            "Blob"
        ],
        "Description": [
            "A wobbly cherry-jelly cube \u2014 a superquadric rounded cube rendered with subsurface translucency (Materials 'Jelly'): wrapped diffuse + squared-albedo light bleed give the deep red glow of thick gelatin. Backlit key light shows the through-glow; glossy 70-shininess surface. Same atmosphere stack as Honey_Drop."
        ],
        "Fxyz": [
            "(pow(pow(abs(x/0.85),4)+pow(abs(y/0.85),4)+pow(abs((z-0.8)/0.8),4),0.25)-1)"
        ],
        "Name": [
            "Jelly_Cube"
        ],
        "RTSphereTrace": false,
        "Xmax": [
            "1.2"
        ],
        "Xmin": [
            "-1.2"
        ],
        "Ymax": [
            "1.2"
        ],
        "Ymin": [
            "-1.2"
        ],
        "Zmax": [
            "1.8"
        ],
        "Zmin": [
            "-0.05"
        ]
    },
    "Materials": [
        {
            "Name": "Jelly"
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
                2.6,
                -3.9,
                1.9
            ],
            "Target": [
                0,
                0,
                0.75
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
