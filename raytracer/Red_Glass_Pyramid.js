{
    "Iso3D": {
        "Component": [
            "Pyramid"
        ],
        "Fxyz": [
            "min(min(min(min(min(min(min(min(min(min(min(min(min(sqrt((x-(-1))^2+(y-(-1))^2+(z-(0.5))^2)-0.5,sqrt((x-(-1))^2+(y-(0))^2+(z-(0.5))^2)-0.5),sqrt((x-(-1))^2+(y-(1))^2+(z-(0.5))^2)-0.5),sqrt((x-(0))^2+(y-(-1))^2+(z-(0.5))^2)-0.5),sqrt((x-(0))^2+(y-(0))^2+(z-(0.5))^2)-0.5),sqrt((x-(0))^2+(y-(1))^2+(z-(0.5))^2)-0.5),sqrt((x-(1))^2+(y-(-1))^2+(z-(0.5))^2)-0.5),sqrt((x-(1))^2+(y-(0))^2+(z-(0.5))^2)-0.5),sqrt((x-(1))^2+(y-(1))^2+(z-(0.5))^2)-0.5),sqrt((x-(-0.5))^2+(y-(-0.5))^2+(z-(1.2071))^2)-0.5),sqrt((x-(-0.5))^2+(y-(0.5))^2+(z-(1.2071))^2)-0.5),sqrt((x-(0.5))^2+(y-(-0.5))^2+(z-(1.2071))^2)-0.5),sqrt((x-(0.5))^2+(y-(0.5))^2+(z-(1.2071))^2)-0.5),sqrt((x-(0))^2+(y-(0))^2+(z-(1.9142))^2)-0.5)"
        ],
        "Name": [
            "Red_Glass_Pyramid"
        ],
        "Xmax": [
            "1.5"
        ],
        "Xmin": [
            "-1.5"
        ],
        "Ymax": [
            "1.5"
        ],
        "Ymin": [
            "-1.5"
        ],
        "Zmax": [
            "2.45"
        ],
        "Zmin": [
            "-0.05"
        ],
        "Description": [
            "The classic red glass-spheres pyramid \u2014 a faithful POV-Ray port: eta-scaled Snell refraction, chord-aware Beer-Lambert glass shadows with caustic focus, POV fade_color 0.6 with FadeDistance 0.8, fresnel mirror 0.08-0.25 (tracer defaults), additive white dielectric specular (Glass.Spec), hexId hexagon floor with radial distance fade, POV sky_sphere-style sky (GradientPower 7, fBm cumulus bank), filmic tone mapping, pinned camera with a camera-side key light. RTSphereTrace traces the exact sphere SDF."
        ],
        "RTSphereTrace": true
    },
    "Texture": {
        "Colors": [
            "R=0.6",
            "G=0.0",
            "B=0.02",
            "T=1"
        ],
        "Name": "RedGlass",
        "Noise": ""
    },
    "RayTrace": {
        "Global": {
            "Samples": 4,
            "ToneMapping": "filmic"
        },
        "Glass": {
            "Ior": 1.5,
            "FadeDistance": 0.8,
            "FadePower": 2,
            "Glow": 0.2,
            "Spec": 1.0
        },
        "Lighting": {
            "Shadows": true,
            "SoftRadius": 0.12,
            "Lights": [
                {
                    "Type": "area",
                    "Position": [
                        -1.5,
                        -6.0,
                        6.0
                    ],
                    "Color": [
                        1,
                        1,
                        1
                    ],
                    "Intensity": 2.0,
                    "Radius": 0.06,
                    "Shininess": 90
                },
                {
                    "Type": "point",
                    "Position": [
                        5.5,
                        0.5,
                        3.5
                    ],
                    "Color": [
                        0.8,
                        0.85,
                        1.0
                    ],
                    "Intensity": 0.55,
                    "Shininess": 25
                },
                {
                    "Type": "point",
                    "Position": [
                        1.0,
                        6.0,
                        4.5
                    ],
                    "Color": [
                        1.0,
                        0.99,
                        0.96
                    ],
                    "Intensity": 0.9,
                    "Shininess": 30
                }
            ]
        },
        "AmbientOcclusion": {
            "Radius": 0.08,
            "Intensity": 0.5
        },
        "Background": {
            "Top": [
                0.26,
                0.27,
                1.0
            ],
            "Bottom": [
                0.6,
                0.62,
                0.94
            ],
            "Axis": [
                0,
                0,
                1
            ],
            "Clouds": 0.8,
            "Sun": {
                "Direction": [
                    0.3,
                    0.8,
                    0.55
                ],
                "Color": [
                    1.0,
                    0.96,
                    0.86
                ],
                "Angle": 1.5,
                "Feather": 0.9
            },
            "GradientPower": 7
        },
        "Floor": {
            "Checker": true,
            "Pattern": "hex",
            "Low": 0.33,
            "High": 0.82,
            "Cells": 8,
            "DistanceFade": 0.007
        },
        "Camera": {
            "Position": [
                1.7,
                -5.2,
                1.95
            ],
            "Target": [
                0.0,
                0.0,
                1.05
            ],
            "Up": [
                0.0,
                0.0,
                1.0
            ],
            "FOV": 38
        },
        "Texture": {
            "Colors": [
                "R=0.6",
                "G=0.0",
                "B=0.02",
                "T=1"
            ],
            "Name": "RedGlass",
            "Noise": ""
        }
    }
}
