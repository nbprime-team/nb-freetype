/* The four modules this renderer registers: TrueType outlines, the sfnt container
 * services they sit on, the autohinter, and the grayscale rasteriser.
 * FT_USE_MODULE is defined by FreeType's ftinit.c before it includes this. */
FT_USE_MODULE( FT_Module_Class, autofit_module_class )
FT_USE_MODULE( FT_Driver_ClassRec, tt_driver_class )
FT_USE_MODULE( FT_Module_Class, sfnt_module_class )
FT_USE_MODULE( FT_Renderer_Class, ft_smooth_renderer_class )
