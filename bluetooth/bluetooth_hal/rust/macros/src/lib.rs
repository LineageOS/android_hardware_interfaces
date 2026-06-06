/*
 * Copyright 2026 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

extern crate proc_macro;

use proc_macro::TokenStream;
use quote::quote;
use syn::{parse_macro_input, Error, ItemEnum, Type};

/// An attribute macro that defines a HAL enum with a specific numeric representation.
///
/// It automatically:
/// 1. Adds `#[repr(type)]`.
/// 2. Derives `Debug`, `Clone`, `Copy`, `PartialEq`, `Eq`, and `num_enum::TryFromPrimitive`.
/// 3. Implements `fmt::Display` using the `Debug` representation.
/// 4. Implements `From<Enum> for type`.
///
/// # Example
/// ```
/// #[hal_enum(u8)]
/// pub enum MyEnum {
///     A = 0,
///     B = 1,
/// }
/// ```
#[proc_macro_attribute]
pub fn hal_enum(args: TokenStream, input: TokenStream) -> TokenStream {
    let repr = parse_macro_input!(args as Type);
    let item_enum = parse_macro_input!(input as ItemEnum);

    let name = &item_enum.ident;

    // Check for existing #[repr] attributes to prevent conflicts
    for attr in &item_enum.attrs {
        if attr.path().is_ident("repr") {
            return Error::new_spanned(
                attr,
                "#[hal_enum] already handles #[repr]. Please remove the manual #[repr] attribute \
                 and specify the representation type as an argument to the macro \
                 (e.g., #[hal_enum(u8)]).",
            )
            .to_compile_error()
            .into();
        }
    }

    // Ensure all variants have explicit values and are unit variants
    for variant in &item_enum.variants {
        if !matches!(variant.fields, syn::Fields::Unit) {
            return Error::new_spanned(
                variant,
                "#[hal_enum] only supports unit variants (variants without fields).",
            )
            .to_compile_error()
            .into();
        }

        if variant.discriminant.is_none() {
            return Error::new_spanned(
                variant,
                "All variants in a hal_enum must have explicit values (e.g., Variant = 0)",
            )
            .to_compile_error()
            .into();
        }
    }

    let expanded = quote! {
        #[derive(Debug, Clone, Copy, PartialEq, Eq, num_enum::TryFromPrimitive)]
        #[repr(#repr)]
        #item_enum

        impl From<#name> for #repr {
            fn from(v: #name) -> Self {
                v as #repr
            }
        }
    };

    TokenStream::from(expanded)
}
