
export const CARGO_PROFILES = {

    electronics: {

        name: "Eletrônicos",

        description:
            "Perfil experimental para equipamentos eletrônicos.",

        impact_threshold_mps2: 25
    },

    medicine: {

        name: "Medicamentos",

        description:
            "Perfil experimental para produtos farmacêuticos.",

        impact_threshold_mps2: 20
    },

    art: {

        name: "Obras de arte",

        description:
            "Perfil experimental para objetos delicados.",

        impact_threshold_mps2: 15
    },

    custom: {

        name: "Personalizado",

        description:
            "Defina manualmente o limite de impacto.",

        impact_threshold_mps2: null
    }
};
