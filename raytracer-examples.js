{
 "MathModels": [
  {
   "Iso3D": {
    "Component": [
     "Rock_A",
     "Rock_B",
     "Rock_C",
     "Ground"
    ],
    "Description": [
     "Dawn boulders: three rocks hovering above a ground plane in ONE Iso3D scene (four components). Demonstrates HARD SHADOWS (RayTrace.Lighting.Shadows), AMBIENT OCCLUSION contact darkening and warm ATMOSPHERIC FOG, with a two-tone cmpId pigment (rocks vs sand)."
    ],
    "Fxyz": [
     "(x+1.1)*(x+1.1)+(y-0.35)*(y-0.35)+(z-0.15)*(z-0.15)-0.5625",
     "(x-0.7)*(x-0.7)+(y+0.3)*(y+0.3)+(z-0.45)*(z-0.45)-0.3025",
     "(x-0.15)*(x-0.15)+(y-0.9)*(y-0.9)+(z+0.1)*(z+0.1)-0.16",
     "z+0.75"
    ],
    "Grid": [
     "150",
     "120",
     "100",
     "160"
    ],
    "Name": [
     "Boulders_Dawn"
    ],
    "Xmax": [
     "-0.35",
     "1.25",
     "0.55",
     "2.6"
    ],
    "Xmin": [
     "-1.85",
     "0.15",
     "-0.25",
     "-2.6"
    ],
    "Ymax": [
     "1.1",
     "0.25",
     "1.3",
     "2.6"
    ],
    "Ymin": [
     "-0.4",
     "-0.85",
     "0.5",
     "-2.6"
    ],
    "Zmax": [
     "0.9",
     "1.0",
     "0.3",
     "-0.7"
    ],
    "Zmin": [
     "-0.6",
     "-0.1",
     "-0.5",
     "-0.8"
    ]
   },
   "Texture": {
    "Colors": [
     "R=if(cmpId=3, 0.78, 0.44+0.10*sin(5.0*x))",
     "G=if(cmpId=3, 0.71, 0.37+0.09*sin(5.0*y+1.0))",
     "B=if(cmpId=3, 0.58, 0.31+0.07*cos(5.0*z))",
     "T=1"
    ],
    "Name": "DawnRocks",
    "Noise": ""
   },
   "RayTrace": {
    "Global": {
     "Samples": 3
    },
    "Lighting": {
     "Shadows": true
    },
    "AmbientOcclusion": {
     "Radius": 0.09,
     "Intensity": 0.85
    },
    "Atmosphere": {
     "Fog": {
      "Color": [
       0.93,
       0.72,
       0.55
      ],
      "Density": 0.1
     }
    }
   }
  },
  {
   "Param3D": {
    "Component": [
     "Bub_0",
     "Bub_1",
     "Bub_2",
     "Bub_3",
     "Bub_4",
     "Bub_5",
     "Pool"
    ],
    "Description": [
     "Six translucent soap bubbles floating over a dark pool. One sphere formula reused for six components via CmpId(0) (Import list); the T (alpha) channel makes the bubbles TRANSPARENT (the ray tracer re-traces behind them). Demonstrates SOFT SHADOWS (SoftRadius), ambient occlusion and cool fog. Component 6 is the opaque pool floor."
    ],
    "Import": [
     "CmpId"
    ],
    "Fx": [
     "(-1.3+1.05*(CmpId(0)%3))+(0.42+0.16*(CmpId(0)%2))*cos(v)*cos(u)",
     "(-1.3+1.05*(CmpId(0)%3))+(0.42+0.16*(CmpId(0)%2))*cos(v)*cos(u)",
     "(-1.3+1.05*(CmpId(0)%3))+(0.42+0.16*(CmpId(0)%2))*cos(v)*cos(u)",
     "(-1.3+1.05*(CmpId(0)%3))+(0.42+0.16*(CmpId(0)%2))*cos(v)*cos(u)",
     "(-1.3+1.05*(CmpId(0)%3))+(0.42+0.16*(CmpId(0)%2))*cos(v)*cos(u)",
     "(-1.3+1.05*(CmpId(0)%3))+(0.42+0.16*(CmpId(0)%2))*cos(v)*cos(u)",
     "u"
    ],
    "Fy": [
     "(-0.55+1.1*floor(CmpId(0)/3))+(0.42+0.16*(CmpId(0)%2))*cos(v)*sin(u)",
     "(-0.55+1.1*floor(CmpId(0)/3))+(0.42+0.16*(CmpId(0)%2))*cos(v)*sin(u)",
     "(-0.55+1.1*floor(CmpId(0)/3))+(0.42+0.16*(CmpId(0)%2))*cos(v)*sin(u)",
     "(-0.55+1.1*floor(CmpId(0)/3))+(0.42+0.16*(CmpId(0)%2))*cos(v)*sin(u)",
     "(-0.55+1.1*floor(CmpId(0)/3))+(0.42+0.16*(CmpId(0)%2))*cos(v)*sin(u)",
     "(-0.55+1.1*floor(CmpId(0)/3))+(0.42+0.16*(CmpId(0)%2))*cos(v)*sin(u)",
     "v"
    ],
    "Fz": [
     "(0.35+0.45*sin(CmpId(0)*2.1))+(0.42+0.16*(CmpId(0)%2))*sin(v)",
     "(0.35+0.45*sin(CmpId(0)*2.1))+(0.42+0.16*(CmpId(0)%2))*sin(v)",
     "(0.35+0.45*sin(CmpId(0)*2.1))+(0.42+0.16*(CmpId(0)%2))*sin(v)",
     "(0.35+0.45*sin(CmpId(0)*2.1))+(0.42+0.16*(CmpId(0)%2))*sin(v)",
     "(0.35+0.45*sin(CmpId(0)*2.1))+(0.42+0.16*(CmpId(0)%2))*sin(v)",
     "(0.35+0.45*sin(CmpId(0)*2.1))+(0.42+0.16*(CmpId(0)%2))*sin(v)",
     "-1.1"
    ],
    "Name": [
     "Bubble_Cluster"
    ],
    "Umax": [
     "6.2831853",
     "6.2831853",
     "6.2831853",
     "6.2831853",
     "6.2831853",
     "6.2831853",
     "3"
    ],
    "Umin": [
     "0",
     "0",
     "0",
     "0",
     "0",
     "0",
     "-3"
    ],
    "Vmax": [
     "6.2831853",
     "6.2831853",
     "6.2831853",
     "6.2831853",
     "6.2831853",
     "6.2831853",
     "3"
    ],
    "Vmin": [
     "0",
     "0",
     "0",
     "0",
     "0",
     "0",
     "-3"
    ]
   },
   "Texture": {
    "Colors": [
     "R=if(cmpId=6, 0.16, 0.55+0.40*sin(2.3*x+1.0))",
     "G=if(cmpId=6, 0.30, 0.50+0.40*sin(2.3*y+3.0))",
     "B=if(cmpId=6, 0.34, 0.62+0.38*sin(2.3*z+5.0))",
     "T=if(cmpId=6, 1, 0.34+0.12*sin(5.0*x)*sin(5.0*y))"
    ],
    "Name": "SoapPool",
    "Noise": ""
   },
   "RayTrace": {
    "Global": {
     "Samples": 3
    },
    "Lighting": {
     "Shadows": true,
     "SoftRadius": 0.18
    },
    "AmbientOcclusion": {
     "Radius": 0.06,
     "Intensity": 0.8
    },
    "Atmosphere": {
     "Fog": {
      "Color": [
       0.55,
       0.62,
       0.75
      ],
      "Density": 0.03
     }
    }
   }
  },
  {
   "Iso3D": {
    "Component": [
     "JadeBulb"
    ],
    "Const": [
     "MAXD=11",
     "POW=8"
    ],
    "Description": [
     "A power-8 Mandelbulb by recursive eval() (the classic escape-time idiom: the depth counter travels in the eval argument t, slots hold r/phi/theta within each level). Jade banded pigment from the hit position. Demonstrates RECURSIVE FIELDS in the ray tracer: keep Tracing.SphereTrace OFF for escape-time fields (this is not a true distance estimate) and let Global.Batch=256 amortize the recursion."
    ],
    "Funct": [
     "Bulb=psh(0, sqrt(x*x+y*y+z*z))*if((get(0) > 2.0)+(t >= MAXD), get(0)-2.0, psh(1, atan2(y, x))*psh(2, acos(z/max(get(0), 0.000000001)))*eval(pow(get(0), POW)*sin(POW*get(2))*cos(POW*get(1))+x, pow(get(0), POW)*sin(POW*get(2))*sin(POW*get(1))+y, pow(get(0), POW)*cos(POW*get(2))+z, t+1))"
    ],
    "Fxyz": [
     "Bulb(x, y, z, 0)"
    ],
    "Grid": [
     "170"
    ],
    "Name": [
     "Mandelbulb_Jade"
    ],
    "Vect": [
     "4"
    ],
    "Xmax": [
     "1.25"
    ],
    "Xmin": [
     "-1.25"
    ],
    "Ymax": [
     "1.25"
    ],
    "Ymin": [
     "-1.25"
    ],
    "Zmax": [
     "1.25"
    ],
    "Zmin": [
     "-1.25"
    ]
   },
   "Texture": {
    "Colors": [
     "R=0.08+0.18*abs(sin(5.0*z))",
     "G=0.38+0.30*abs(sin(4.0*z+0.7))",
     "B=0.25+0.15*abs(cos(5.0*x))",
     "T=1"
    ],
    "Name": "JadeBands",
    "Noise": ""
   },
   "RayTrace": {
    "Global": {
     "Batch": 256,
     "Samples": 3
    },
    "Lighting": {
     "Shadows": true
    },
    "AmbientOcclusion": {
     "Radius": 0.05,
     "Intensity": 0.9
    },
    "Atmosphere": {
     "Fog": {
      "Color": [
       0.45,
       0.6,
       0.52
      ],
      "Density": 0.045
     }
    }
   }
  },
  {
   "Param3D": {
    "Component": [
     "Nautilus"
    ],
    "Const": [
     "NA=0.055",
     "NB=0.184",
     "NK=0.85"
    ],
    "Description": [
     "A log-spiral nautilus shell: the tube radius grows with the spiral (whorls never intersect) and sinusoidal growth ribs ring the shell. Demonstrates SOFT SHADOWS and ambient occlusion on an organic parametric surface."
    ],
    "Funct": [
     "Rad=NA*exp(NB*u)",
     "Tub=NK*NA*exp(NB*u)*(1+0.05*sin(17*u))"
    ],
    "Fx": [
     "(Rad(u)+Tub(u)*cos(v))*cos(u)"
    ],
    "Fy": [
     "(Rad(u)+Tub(u)*cos(v))*sin(u)"
    ],
    "Fz": [
     "Tub(u)*sin(v)"
    ],
    "Name": [
     "Nautilus_Spiral"
    ],
    "Umax": [
     "12.5663706"
    ],
    "Umin": [
     "0"
    ],
    "Vmax": [
     "6.2831853"
    ],
    "Vmin": [
     "0"
    ]
   },
   "Texture": {
    "Colors": [
     "R=0.78+0.14*abs(sin(8.5*u))",
     "G=0.60+0.16*abs(sin(8.5*u+0.8))",
     "B=0.44+0.12*abs(cos(8.5*u))",
     "T=1"
    ],
    "Name": "ShellWarm",
    "Noise": ""
   },
   "RayTrace": {
    "Global": {
     "Samples": 3
    },
    "Lighting": {
     "Shadows": true,
     "SoftRadius": 0.12
    },
    "AmbientOcclusion": {
     "Radius": 0.05,
     "Intensity": 0.55
    },
    "Atmosphere": {
     "Fog": {
      "Color": [
       0.85,
       0.8,
       0.72
      ],
      "Density": 0.015
     }
    }
   }
  },
  {
   "Param3D": {
    "Component": [
     "Knot",
     "Floor"
    ],
    "Const": [
     "RR=0.42",
     "TT=0.15",
     "RA=0.1",
     "FR=12"
    ],
    "Description": [
     "A chrome trefoil knot built as a THICKENED (2,3) TORUS KNOT: a ribbed circular cross-section (Tub) swept along the core curve of a torus whose minor circle turns 1.5x per revolution - the classic cheap parametrisation of torus knots (~7 trig calls per point, versus hundreds for a Frenet tube frame). The flat three-function Funct chain (Rad/Hgt/Tub) showcases component functions without any nesting cost. Demonstrates POV-Ray style MIRROR REFLECTION with fresnel and metallic tint (RayTrace.Reflection) at depth 3, hard shadows and ambient occlusion over a dark floor."
    ],
    "Funct": [
     "Rad=RR*cos(1.5*u)",
     "Hgt=RR*sin(1.5*u)",
     "Tub=TT*(1+RA*cos(FR*u))"
    ],
    "Fx": [
     "(1+Rad(u)+Tub(u)*cos(v))*cos(u)",
     "u"
    ],
    "Fy": [
     "(1+Rad(u)+Tub(u)*cos(v))*sin(u)",
     "v"
    ],
    "Fz": [
     "Hgt(u)+Tub(u)*sin(v)",
     "-1.4"
    ],
    "Name": [
     "Chrome_Trefoil"
    ],
    "Umax": [
     "12.5663706",
     "3"
    ],
    "Umin": [
     "0",
     "-3"
    ],
    "Vmax": [
     "6.2831853",
     "3"
    ],
    "Vmin": [
     "0",
     "-3"
    ]
   },
   "Texture": {
    "Colors": [
     "R=if(cmpId=0, 0.85, 0.15)",
     "G=if(cmpId=0, 0.87, 0.15)",
     "B=if(cmpId=0, 0.93, 0.16)",
     "T=1"
    ],
    "Name": "ChromeFloor",
    "Noise": ""
   },
   "RayTrace": {
    "Global": {
     "Samples": 3
    },
    "Reflection": {
     "Max": 0.92,
     "Min": 0.05,
     "Fresnel": true,
     "Ior": 1.9,
     "Falloff": 1.2,
     "Metallic": true,
     "Exponent": 1.05,
     "Depth": 3
    },
    "Lighting": {
     "Shadows": true
    },
    "AmbientOcclusion": {
     "Radius": 0.05,
     "Intensity": 0.8
    }
   }
  },
  {
   "Param3D": {
    "Component": [
     "Silk"
    ],
    "Description": [
     "A classic Mobius strip in flowing silk colours (the pigment sweeps along u). Demonstrates DEPTH OF FIELD (Camera.Aperture 0.05 \u2014 raise the Samples slider to 4x4 for smooth bokeh), soft shadows, gentle fog and ambient occlusion on a one-sided-in-practice surface (the ray tracer shades both sides)."
    ],
    "Fx": [
     "(2+0.75*v*cos(u/2))*cos(u)"
    ],
    "Fy": [
     "(2+0.75*v*cos(u/2))*sin(u)"
    ],
    "Fz": [
     "0.75*v*sin(u/2)"
    ],
    "Name": [
     "Mobius_Silk"
    ],
    "Umax": [
     "6.2831853"
    ],
    "Umin": [
     "0"
    ],
    "Vmax": [
     "1"
    ],
    "Vmin": [
     "-1"
    ]
   },
   "Texture": {
    "Colors": [
     "R=0.72+0.24*sin(u)",
     "G=0.34+0.28*sin(u+2.1)",
     "B=0.55+0.24*sin(u+4.2)",
     "T=1"
    ],
    "Name": "SilkSweep",
    "Noise": ""
   },
   "RayTrace": {
    "Global": {
     "Samples": 3
    },
    "Camera": {
     "Aperture": 0.05
    },
    "Lighting": {
     "Shadows": true,
     "SoftRadius": 0.2
    },
    "AmbientOcclusion": {
     "Radius": 0.07,
     "Intensity": 0.8
    },
    "Atmosphere": {
     "Fog": {
      "Color": [
       0.6,
       0.55,
       0.7
      ],
      "Density": 0.012
     }
    }
   }
  },
  {
   "Param3D": {
    "Component": [
     "Lagoon"
    ],
    "Const": [
     "R0=2.1",
     "WW=0.22"
    ],
    "Description": [
     "A coral atoll: a gaussian ring island in a lagoon, with a turbulent NoiseW warp mottling the pigment. The colour ramp is pure math \u2014 two smooth tanh weights blend deep water / sand / vegetation by height (z). Demonstrates atmospheric fog with maritime haze, soft shadows, depth of field and a Noise-warped texture (Import: NoiseW)."
    ],
    "Fx": [
     "u"
    ],
    "Fy": [
     "v"
    ],
    "Fz": [
     "0.85*exp(-((sqrt(u*u+v*v)-R0)*(sqrt(u*u+v*v)-R0))/WW)-0.30+0.04*sin(3.1*u)*cos(2.7*v)"
    ],
    "Import": [
     "NoiseW"
    ],
    "Name": [
     "Atoll_Lagoon"
    ],
    "Umax": [
     "3.4"
    ],
    "Umin": [
     "-3.4"
    ],
    "Vmax": [
     "3.4"
    ],
    "Vmin": [
     "-3.4"
    ]
   },
   "Texture": {
    "Colors": [
     "R=0.06+0.66*(0.5+0.5*tanh(4.5*(z+0.02)))-0.30*(0.5+0.5*tanh(4.5*(z+0.02)))*(0.5+0.5*tanh(4.5*(z-0.45)))",
     "G=0.24+0.42*(0.5+0.5*tanh(4.5*(z+0.02)))-0.06*(0.5+0.5*tanh(4.5*(z+0.02)))*(0.5+0.5*tanh(4.5*(z-0.45)))",
     "B=0.52-0.40*(0.5+0.5*tanh(4.5*(z+0.02)))+0.10*(0.5+0.5*tanh(4.5*(z+0.02)))*(0.5+0.5*tanh(4.5*(z-0.45)))",
     "T=1"
    ],
    "Name": "LagoonRamp",
    "Noise": "NoiseW(1.5*x,1.5*y,1.5*z,(3),(2),(0))"
   },
   "RayTrace": {
    "Global": {
     "Samples": 3
    },
    "Camera": {
     "Aperture": 0.035
    },
    "Lighting": {
     "Shadows": true,
     "SoftRadius": 0.25
    },
    "AmbientOcclusion": {
     "Radius": 0.05,
     "Intensity": 0.6
    },
    "Atmosphere": {
     "Fog": {
      "Color": [
       0.72,
       0.82,
       0.92
      ],
      "Density": 0.055
     }
    }
   }
  },
  {
   "Iso3D": {
    "Component": [
     "Gyroid"
    ],
    "Description": [
     "The gyroid minimal surface (triply periodic) \u2014 a cathedral of crevices. THE ambient occlusion showcase: Radius 0.13 with 16 samples darkens every lattice valley while the emerald pigment keeps the ridges bright."
    ],
    "Fxyz": [
     "sin(x)*cos(y)+sin(y)*cos(z)+sin(z)*cos(x)"
    ],
    "Grid": [
     "190"
    ],
    "Name": [
     "Gyroid_Cathedral"
    ],
    "Xmax": [
     "3.3"
    ],
    "Xmin": [
     "-3.3"
    ],
    "Ymax": [
     "3.3"
    ],
    "Ymin": [
     "-3.3"
    ],
    "Zmax": [
     "3.3"
    ],
    "Zmin": [
     "-3.3"
    ]
   },
   "Texture": {
    "Colors": [
     "R=0.10+0.20*abs(sin(1.5*x))",
     "G=0.55+0.25*abs(sin(1.5*y+1.0))",
     "B=0.35+0.15*abs(cos(1.5*z))",
     "T=1"
    ],
    "Name": "EmeraldGyroid",
    "Noise": ""
   },
   "RayTrace": {
    "Global": {
     "Samples": 3
    },
    "Lighting": {
     "Shadows": true
    },
    "AmbientOcclusion": {
     "Radius": 0.13,
     "Intensity": 1.0,
     "Samples": 16
    },
    "Atmosphere": {
     "Fog": {
      "Color": [
       0.35,
       0.5,
       0.42
      ],
      "Density": 0.05
     }
    }
   }
  },
  {
   "Iso3D": {
    "Component": [
     "Shell"
    ],
    "Description": [
     "A hollow pearl shell \u2014 the product (r2-1)*(r2-0.72) puts BOTH spheres in one level set \u2014 perforated by a CND lattice condition (material exists only where 1.2+sin(7x)sin(7y)sin(7z) keeps it). Demonstrates CND CLIPPING in the ray tracer plus depth of field."
    ],
    "Cnd": [
     "1.2+sin(7*x)*sin(7*y)*sin(7*z)"
    ],
    "Fxyz": [
     "(x*x+y*y+z*z-1)*(x*x+y*y+z*z-0.72)"
    ],
    "Grid": [
     "180"
    ],
    "Name": [
     "Perforated_Shell"
    ],
    "Xmax": [
     "1.15"
    ],
    "Xmin": [
     "-1.15"
    ],
    "Ymax": [
     "1.15"
    ],
    "Ymin": [
     "-1.15"
    ],
    "Zmax": [
     "1.15"
    ],
    "Zmin": [
     "-1.15"
    ]
   },
   "Texture": {
    "Colors": [
     "R=0.82+0.12*sin(9*x)",
     "G=0.78+0.12*sin(9*y+1.0)",
     "B=0.72+0.14*sin(9*z+2.0)",
     "T=1"
    ],
    "Name": "Pearl",
    "Noise": ""
   },
   "RayTrace": {
    "Global": {
     "Samples": 3
    },
    "Camera": {
     "Aperture": 0.045
    },
    "Lighting": {
     "Shadows": true
    },
    "AmbientOcclusion": {
     "Radius": 0.035,
     "Intensity": 0.75
    }
   }
  },
  {
   "Param3D_C": {
    "Component": [
     "nebula"
    ],
    "Description": [
     "A lifted domain-colouring nebula (Param3D_C): height = tanh(0.6*log|((Z^3+0.5)(Z^2-2+i)/(Z^2-Z-1.5+2i))|) over the complex plane \u2014 funnel singularities at the zeros, spikes at the pole inside the domain. Complex fields now evaluate through the batched complex Eval4 (~7x faster). Demonstrates the full atmosphere stack: depth of field, violet fog, ambient occlusion, 4x4 sampling."
    ],
    "Fx": [
     "u"
    ],
    "Fy": [
     "v"
    ],
    "Fz": [
     "tanh(0.6*log(abs(((Z^3+0.5)*(Z^2-2+1i))/(Z*Z-Z-1.5+2i))+0.000000001))"
    ],
    "Name": [
     "LDC_Nebula"
    ],
    "Umax": [
     "1.6"
    ],
    "Umin": [
     "-1.6"
    ],
    "Vmax": [
     "1.6"
    ],
    "Vmin": [
     "-1.6"
    ]
   },
   "Texture": {
    "Colors": [
     "R=0.35+0.55*(0.5+0.5*sin(2.5*z))",
     "G=0.25+0.35*(0.5+0.5*sin(2.5*z+2.1))",
     "B=0.65+0.30*(0.5+0.5*sin(2.5*z+4.2))",
     "T=1"
    ],
    "Name": "NebulaBands",
    "Noise": ""
   },
   "RayTrace": {
    "Global": {
     "Samples": 4
    },
    "Camera": {
     "Aperture": 0.1
    },
    "Lighting": {
     "Shadows": true
    },
    "AmbientOcclusion": {
     "Radius": 0.05,
     "Intensity": 0.7
    },
    "Atmosphere": {
     "Fog": {
      "Color": [
       0.3,
       0.25,
       0.45
      ],
      "Density": 0.05
     }
    }
   }
  }
 ],
 "TexturesList": [],
 "PigmentsList": []
}